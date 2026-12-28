/* C22/RR06-RR09: actual Vulkan resources for the reached GL command vocabulary.
 * Evidence: c08a90/c09190 and a recorded trace. Names are
 * logical32-bit identities; all images/views/memory/samplers remain private.
 * Correctness-first owner-only queue synchronization; no GPU result invented. */
#include "guest_vk_resources.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdatomic.h>
#include <limits.h>
#include <stdio.h>
enum { TEXTURES=4096,SAMPLERS=256,TARGETS=512,PAIRS=4096 };
#define FUNCTIONS(X) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CreateBufferView) X(DestroyBufferView) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(QueueSubmit) X(QueueWaitIdle) X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImage) X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdClearAttachments) X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer)
typedef struct {uint32_t gl;VkFormat vk;uint32_t block,bytes;VkImageAspectFlags aspect;} Format;
static const Format formats[]={
 {0x8058,VK_FORMAT_R8G8B8A8_UNORM,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x8229,VK_FORMAT_R8_UNORM,1,1,VK_IMAGE_ASPECT_COLOR_BIT},{0x822b,VK_FORMAT_R8G8_UNORM,1,2,VK_IMAGE_ASPECT_COLOR_BIT},
 {0x822c,VK_FORMAT_R16G16_UNORM,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x822d,VK_FORMAT_R16_SFLOAT,1,2,VK_IMAGE_ASPECT_COLOR_BIT},{0x822f,VK_FORMAT_R16G16_SFLOAT,1,4,VK_IMAGE_ASPECT_COLOR_BIT},
 {0x881a,VK_FORMAT_R16G16B16A16_SFLOAT,1,8,VK_IMAGE_ASPECT_COLOR_BIT},{0x822e,VK_FORMAT_R32_SFLOAT,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x8814,VK_FORMAT_R32G32B32A32_SFLOAT,1,16,VK_IMAGE_ASPECT_COLOR_BIT},
 {0x8c3a,VK_FORMAT_B10G11R11_UFLOAT_PACK32,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x8059,VK_FORMAT_A2B10G10R10_UNORM_PACK32,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x8056,VK_FORMAT_R4G4B4A4_UNORM_PACK16,1,2,VK_IMAGE_ASPECT_COLOR_BIT},
 {0x8236,VK_FORMAT_R32_UINT,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x8235,VK_FORMAT_R32_SINT,1,4,VK_IMAGE_ASPECT_COLOR_BIT},{0x823b,VK_FORMAT_R32G32_SINT,1,8,VK_IMAGE_ASPECT_COLOR_BIT},
 {0x8cac,VK_FORMAT_D32_SFLOAT,1,4,VK_IMAGE_ASPECT_DEPTH_BIT},{0x8cad,VK_FORMAT_D32_SFLOAT_S8_UINT,1,8,VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT},
 {0x83f0,VK_FORMAT_BC1_RGB_UNORM_BLOCK,4,8,VK_IMAGE_ASPECT_COLOR_BIT},{0x8c4c,VK_FORMAT_BC1_RGB_SRGB_BLOCK,4,8,VK_IMAGE_ASPECT_COLOR_BIT},{0x83f3,VK_FORMAT_BC3_UNORM_BLOCK,4,16,VK_IMAGE_ASPECT_COLOR_BIT},{0x8c4f,VK_FORMAT_BC3_SRGB_BLOCK,4,16,VK_IMAGE_ASPECT_COLOR_BIT},
 {0x8dbb,VK_FORMAT_BC4_UNORM_BLOCK,4,8,VK_IMAGE_ASPECT_COLOR_BIT},{0x8dbc,VK_FORMAT_BC4_SNORM_BLOCK,4,8,VK_IMAGE_ASPECT_COLOR_BIT},{0x8dbd,VK_FORMAT_BC5_UNORM_BLOCK,4,16,VK_IMAGE_ASPECT_COLOR_BIT},{0x8e8c,VK_FORMAT_BC7_UNORM_BLOCK,4,16,VK_IMAGE_ASPECT_COLOR_BIT}};
typedef struct Storage {VkImage image;VkDeviceMemory memory;Format format;uint32_t width,height,depth,levels,layers,refs,target;VkImageUsageFlags usage;} Storage;
typedef struct Sampler {uint32_t alive,refs,min,mag,wrap[3],compare_mode,compare;float anisotropy,min_lod,max_lod,bias,border[4];VkSampler handle;} Sampler;
typedef struct {uint32_t alive,refs,target,base,max,level,levels,layer,layers,mode;Storage *storage;Format format;VkImageView view;VkBufferView buffer_view;fgo_id buffer;Sampler *defaults;} Texture;
typedef struct {uint32_t tex,sampler,resident;uint64_t token;} Pair;
typedef struct {Storage *storage;Format format;uint32_t mip,layer,layers;VkImageView view;} Attachment;
typedef struct {uint32_t alive,draw_count,draw[3],built,width,height,layers,depth_counted;Attachment attachment[4];VkRenderPass render;VkFramebuffer framebuffer;} Target;
typedef struct {Storage *storage;VkImageView view;VkFormat format;uint32_t access,level,layer,layered,texture;} ImageBinding;
struct fgo_vk_guest_resources {
 fgo_vk_guest_environment env;fgo_device *device;fgo_vk_guest_resource_stats stats;
#define DECLARE(n) PFN_vk##n n;
 FUNCTIONS(DECLARE)
#undef DECLARE
 VkCommandPool pool;VkCommandBuffer command;VkFence fence;uint32_t pending,failed,closing;
 VkBuffer staging;VkDeviceMemory staging_memory;
 Texture textures[TEXTURES];Sampler samplers[SAMPLERS];Pair pairs[PAIRS];uint32_t ntex,nsamp,npair,generation;
 Target targets[TARGETS];uint32_t ntarget,bound_target;
 Target default_color;uint32_t default_color_initialized;
 uint32_t unit_tex[48][5],unit_sampler[48],unpack_alignment;
 ImageBinding images[48];
};
static atomic_uint generation=1;
static int owner(fgo_vk_guest_resources *r){return r && r->env.owner_thread(r->env.user);}
static fgo_status error(fgo_vk_guest_resources *r,VkResult code,const char *what){if(code==VK_SUCCESS)return FGO_OK;char msg[192];snprintf(msg,sizeof msg,"C22 %s failed: VkResult%d",what,(int)code);fgo_log(r->env.diagnostics,2,msg);return code==VK_TIMEOUT?FGO_UNAVAILABLE:FGO_DRIVER_ERROR;}
static const Format *format(uint32_t gl){for(size_t i=0;i<sizeof formats/sizeof *formats;++i)if(formats[i].gl==gl)return &formats[i];return NULL;}
static Texture *texture(fgo_vk_guest_resources *r,uint32_t id){return id && id<=r->ntex && r->textures[id-1].alive?&r->textures[id-1]:NULL;}
static Sampler *sampler(fgo_vk_guest_resources *r,uint32_t id){return id && id<=r->nsamp && r->samplers[id-1].alive?&r->samplers[id-1]:NULL;}
static Target *target(fgo_vk_guest_resources *r,uint32_t id){return id && id<=r->ntarget && r->targets[id-1].alive?&r->targets[id-1]:NULL;}
static int target_index(uint32_t t){return t==0xde1?0:t==0x8513?1:t==0x806f?2:t==0x8c1a?3:t==0x8c2a?4:-1;}
static fgo_status sync_queue(fgo_vk_guest_resources *r){if(r->env.flush_recording){fgo_status s=r->env.flush_recording(r->env.user);if(s)return s;}return error(r,r->QueueWaitIdle(r->env.queue),"queue completion");}
static fgo_status allocation(fgo_vk_guest_resources *r,VkMemoryRequirements req,VkMemoryPropertyFlags flags,VkDeviceMemory *out){
 uint32_t i;for(i=0;i<r->env.memory.memoryTypeCount;++i)if((req.memoryTypeBits&(1u<<i)) && (r->env.memory.memoryTypes[i].propertyFlags&flags)==flags)break;
 if(i==r->env.memory.memoryTypeCount)return FGO_UNAVAILABLE;
 VkMemoryAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;a.allocationSize=req.size;a.memoryTypeIndex=i;
 fgo_status s=error(r,r->AllocateMemory(r->env.device,&a,NULL,out),"allocate image/staging memory");if(!s)++r->stats.device_memories_allocated;return s;
}
static void free_memory(fgo_vk_guest_resources *r,VkDeviceMemory m){if(m){r->FreeMemory(r->env.device,m,NULL);++r->stats.device_memories_released;}}
static void release_storage(fgo_vk_guest_resources *r,Storage *s){if(!s || --s->refs)return;if(s->image){r->DestroyImage(r->env.device,s->image,NULL);++r->stats.images_released;}free_memory(r,s->memory);free(s);}
static fgo_status release_texture(fgo_vk_guest_resources *r,Texture *t){
 if(!t->refs)return FGO_OK;if(t->refs>1){--t->refs;return FGO_OK;}
 /* A failed provider leaves this last reference and every native object owned.
    Queue completion has already been established by delete/close callers. */
 if(t->buffer){fgo_status status=r->env.release_buffer?r->env.release_buffer(r->env.user,r->device,t->buffer):fgo_resource_release(r->device,t->buffer);if(status){++r->stats.errors;fgo_log(r->env.diagnostics,2,"C22 retained texel-buffer reference release failed; ownership retained");return status;}}
 if(t->view){r->DestroyImageView(r->env.device,t->view,NULL);++r->stats.views_released;}
 if(t->buffer_view){r->DestroyBufferView(r->env.device,t->buffer_view,NULL);++r->stats.buffer_views_released;}
 if(t->defaults){if(t->defaults->handle){r->DestroySampler(r->env.device,t->defaults->handle,NULL);++r->stats.native_samplers_released;}free(t->defaults);}
 release_storage(r,t->storage);memset(t,0,sizeof *t);return FGO_OK;
}
static void release_sampler(fgo_vk_guest_resources *r,Sampler *s){if(!s->refs || --s->refs)return;if(s->handle){r->DestroySampler(r->env.device,s->handle,NULL);++r->stats.native_samplers_released;}memset(s,0,sizeof *s);}
static void invalidate_target(fgo_vk_guest_resources *r,Target *t){
 if(t->framebuffer){r->DestroyFramebuffer(r->env.device,t->framebuffer,NULL);++r->stats.framebuffers_released;t->framebuffer=VK_NULL_HANDLE;}
 if(t->render){r->DestroyRenderPass(r->env.device,t->render,NULL);t->render=VK_NULL_HANDLE;}
 for(unsigned i=0;i<4;++i)if(t->attachment[i].view){r->DestroyImageView(r->env.device,t->attachment[i].view,NULL);++r->stats.views_released;t->attachment[i].view=VK_NULL_HANDLE;}t->built=0;
}
static void release_target(fgo_vk_guest_resources *r,Target *t){invalidate_target(r,t);for(unsigned i=0;i<4;++i)release_storage(r,t->attachment[i].storage);memset(t,0,sizeof *t);}
static void release_image_binding(fgo_vk_guest_resources *r,ImageBinding *b){if(b->view){r->DestroyImageView(r->env.device,b->view,NULL);++r->stats.views_released;}release_storage(r,b->storage);memset(b,0,sizeof *b);}
static void free_staging(fgo_vk_guest_resources *r){if(r->staging)r->DestroyBuffer(r->env.device,r->staging,NULL);free_memory(r,r->staging_memory);r->staging=VK_NULL_HANDLE;r->staging_memory=VK_NULL_HANDLE;}
static fgo_status begin(fgo_vk_guest_resources *r){if(r->pending || r->failed)return FGO_UNAVAILABLE;
 fgo_status s=error(r,r->ResetCommandPool(r->env.device,r->pool,0),"reset resource command pool");if(s)return s;
 VkCommandBufferBeginInfo b={0};b.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;b.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 return error(r,r->BeginCommandBuffer(r->command,&b),"begin resource commands");}
static fgo_status submit(fgo_vk_guest_resources *r){fgo_status s=error(r,r->EndCommandBuffer(r->command),"end resource commands");if(s)return s;
 s=error(r,r->ResetFences(r->env.device,1,&r->fence),"reset resource fence");if(s)return s;
 VkSubmitInfo info={0};info.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;info.commandBufferCount=1;info.pCommandBuffers=&r->command;
 s=error(r,r->QueueSubmit(r->env.queue,1,&info,r->fence),"submit resource commands");if(s){r->failed=1;return s;}r->pending=1;++r->stats.submissions;
 s=error(r,r->WaitForFences(r->env.device,1,&r->fence,VK_TRUE,UINT64_C(5000000000)),"resource fence completion");if(!s){r->pending=0;free_staging(r);}return s;}
static void barrier(fgo_vk_guest_resources *r,Storage *s,VkImageLayout old,VkAccessFlags from,VkAccessFlags to){
 VkImageMemoryBarrier b={0};b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;b.oldLayout=old;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;b.srcAccessMask=from;b.dstAccessMask=to;
 b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=s->image;b.subresourceRange=(VkImageSubresourceRange){s->format.aspect,0,s->levels,0,s->layers};
 r->CmdPipelineBarrier(r->command,old==VK_IMAGE_LAYOUT_UNDEFINED?VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT:VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&b);++r->stats.barriers;
}
static VkImageViewType view_type(uint32_t target){return target==0x806f?VK_IMAGE_VIEW_TYPE_3D:target==0x8513?VK_IMAGE_VIEW_TYPE_CUBE:target==0x8c1a?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;}
static fgo_status rebuild_view(fgo_vk_guest_resources *r,Texture *t){if(!t->storage)return FGO_INVALID;Storage *s=t->storage;
 if(t->base>=t->levels || t->max<t->base)return FGO_INVALID;
 if(t->mode==0x1901 && !(t->format.aspect&VK_IMAGE_ASPECT_STENCIL_BIT))return FGO_INVALID;
 uint32_t n=t->max>=t->levels?t->levels-t->base:t->max-t->base+1;
 VkImageViewCreateInfo v={0};v.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;v.image=s->image;v.viewType=view_type(t->target);v.format=t->format.vk;
 VkImageAspectFlags aspect=t->format.aspect;if(aspect&VK_IMAGE_ASPECT_DEPTH_BIT)aspect=t->mode==0x1901?VK_IMAGE_ASPECT_STENCIL_BIT:VK_IMAGE_ASPECT_DEPTH_BIT;
 v.subresourceRange=(VkImageSubresourceRange){aspect,t->level+t->base,n,t->layer,t->layers};VkImageView made=VK_NULL_HANDLE;
 fgo_status status=error(r,r->CreateImageView(r->env.device,&v,NULL,&made),"texture image view");if(status)return status;
 ++r->stats.views_created;if(t->view){r->DestroyImageView(r->env.device,t->view,NULL);++r->stats.views_released;}t->view=made;return FGO_OK;
}
static fgo_status storage(fgo_vk_guest_resources *r,Texture *t,uint32_t levels,uint32_t gl,uint32_t w,uint32_t h,uint32_t d){
 const Format *f=format(gl);if(!t || t->storage || !levels || !w || !h || !d)return FGO_INVALID;if(!f)return FGO_UNAVAILABLE;
 if(f->block>1 && !r->env.enabled_features.textureCompressionBC)return FGO_UNAVAILABLE;
 const uint32_t limit=t->target==0x806f?r->env.properties.limits.maxImageDimension3D:r->env.properties.limits.maxImageDimension2D;
 if(w>limit || h>limit || (t->target==0x806f && d>limit) || (t->target==0x8c1a && d>r->env.properties.limits.maxImageArrayLayers))return FGO_UNAVAILABLE;
 uint32_t maxdim=w>h?w:h;if(t->target==0x806f && d>maxdim)maxdim=d;uint32_t maxlevels=1;while(maxdim>1){maxdim>>=1;++maxlevels;}if(levels>maxlevels)return FGO_INVALID;
 if(t->target!=0xde1 && t->target!=0x806f && t->target!=0x8513 && t->target!=0x8c1a)return FGO_UNAVAILABLE;
 if(t->target==0x8513 && w!=h)return FGO_INVALID;
 VkFormatProperties properties;r->env.get_format_properties(r->env.physical,f->vk,&properties);
 VkFormatFeatureFlags features=properties.optimalTilingFeatures;if(!(features&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))return FGO_UNAVAILABLE;
 Storage *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;s->refs=1;s->format=*f;s->width=w;s->height=h;s->depth=t->target==0x806f?d:1;s->layers=t->target==0x8513?6:t->target==0x8c1a?d:1;s->levels=levels;s->target=t->target;
 s->usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
 if(features&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)s->usage|=VK_IMAGE_USAGE_STORAGE_BIT;
 if(f->aspect&VK_IMAGE_ASPECT_DEPTH_BIT){if(features&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)s->usage|=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;}
 else if(features&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)s->usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 VkImageCreateInfo i={0};i.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;i.imageType=t->target==0x806f?VK_IMAGE_TYPE_3D:VK_IMAGE_TYPE_2D;i.format=f->vk;i.extent=(VkExtent3D){w,h,s->depth};i.mipLevels=levels;i.arrayLayers=s->layers;i.samples=VK_SAMPLE_COUNT_1_BIT;i.tiling=VK_IMAGE_TILING_OPTIMAL;i.usage=s->usage;i.sharingMode=VK_SHARING_MODE_EXCLUSIVE;i.flags=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
 if(t->target==0x8513)i.flags|=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
 if(t->target==0x806f){if(r->env.api_version<VK_API_VERSION_1_1){free(s);return FGO_UNAVAILABLE;}i.flags|=VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;}
 fgo_status status=error(r,r->CreateImage(r->env.device,&i,NULL,&s->image),"immutable texture storage");if(!status){++r->stats.images_allocated;VkMemoryRequirements req;r->GetImageMemoryRequirements(r->env.device,s->image,&req);status=allocation(r,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&s->memory);}
 if(!status)status=error(r,r->BindImageMemory(r->env.device,s->image,s->memory,0),"bind texture memory");
 if(status){release_storage(r,s);return status;}t->storage=s;t->format=*f;t->level=0;t->levels=levels;t->layer=0;t->layers=s->layers;
 status=rebuild_view(r,t);if(!status)status=begin(r);if(!status){barrier(r,s,VK_IMAGE_LAYOUT_UNDEFINED,0,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);status=submit(r);}return status;
}
static uint32_t mip(uint32_t size,uint32_t level){uint32_t n=size>>level;return n?n:1;}
static uint16_t half(float f){uint32_t v;memcpy(&v,&f,4);uint32_t sign=(v>>16)&0x8000,ex=(v>>23)&255,frac=v&0x7fffff;
 if(ex==255)return (uint16_t)(sign|0x7c00|(frac?0x200:0));int e=(int)ex-127+15;if(e>=31)return (uint16_t)(sign|0x7c00);
 if(e<=0){if(e<-10)return (uint16_t)sign;frac|=0x800000;unsigned shift=(unsigned)(14-e);uint32_t q=frac>>shift,rem=frac&((1u<<shift)-1),mid=1u<<(shift-1);return (uint16_t)(sign|q+(rem>mid||(rem==mid&&(q&1))));}
 uint32_t q=frac>>13,rem=frac&8191;if(rem>4096 || (rem==4096&&(q&1)))++q;return (uint16_t)(sign|((uint32_t)e<<10)+q);
}
/* Matching public pixel representations, including actually recorded BGRA
   packed4444 font uploads. All caller pointers are borrowed for this call only. */
static fgo_status pixel_data(fgo_vk_guest_resources *r,Format f,uint32_t external,uint32_t type,uint32_t w,uint32_t h,uint32_t d,const void *input,uint8_t **out,uint64_t *bytes){
 if(!input || !w||!h||!d || f.block!=1 || f.aspect==(VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT))return FGO_UNAVAILABLE;
 /* Public pixel representation must match the implemented native encoding.
    Equal byte counts do not prove matching components or numeric semantics. */
 int tuple=0;
 switch(f.gl){
  case 0x8058:tuple=(external==0x1908||external==0x80e1)&&type==0x1401;break;
  case 0x8229:tuple=external==0x1903&&type==0x1401;break;
  case 0x822b:tuple=external==0x8227&&type==0x1401;break;
  case 0x822c:tuple=external==0x8227&&type==0x1403;break;
  case 0x822d:tuple=external==0x1903&&(type==0x140b||type==0x1406);break;
  case 0x822f:tuple=external==0x8227&&(type==0x140b||type==0x1406);break;
  case 0x881a:tuple=(external==0x1908||external==0x80e1)&&(type==0x140b||type==0x1406);break;
  case 0x822e:tuple=external==0x1903&&type==0x1406;break;
  case 0x8814:tuple=(external==0x1908||external==0x80e1)&&type==0x1406;break;
  case 0x8056:tuple=external==0x80e1&&type==0x8365;break;
  case 0x8059:tuple=external==0x1908&&type==0x8368;break;
  case 0x8c3a:tuple=external==0x1907&&type==0x8c3b;break;
  case 0x8235:tuple=external==0x8d94&&type==0x1404;break;
  case 0x8236:tuple=external==0x8d94&&type==0x1405;break;
  case 0x823b:tuple=external==0x8228&&type==0x1404;break;
  case 0x8cac:tuple=external==0x1902&&type==0x1406;break;
  default:break;
 }
 if(!tuple)return FGO_UNAVAILABLE;
 unsigned channels=external==0x1908||external==0x80e1||external==0x8d99?4:external==0x8227||external==0x8228?2:external==0x1907?3:external==0x1903||external==0x1902||external==0x8d94?1:0;
 unsigned unit=type==0x1401?1:type==0x1403||type==0x140b?2:type==0x1404||type==0x1405||type==0x1406?4:0;
 int integer=f.gl==0x8235||f.gl==0x8236||f.gl==0x823b;
 if(integer){if((f.gl==0x8236&&type!=0x1405)||(f.gl!=0x8236&&type!=0x1404)||(external!=0x8d94&&external!=0x8228&&external!=0x8d99))return FGO_UNAVAILABLE;}
 else if(external==0x8d94||external==0x8228||external==0x8d99)return FGO_UNAVAILABLE;
 uint32_t source_bytes=channels*unit;int convert_half=0,packed4444=0;
 if(f.gl==0x8056 && external==0x80e1 && type==0x8365){source_bytes=2;packed4444=1;}
 else if((f.gl==0x8c3a && external==0x1907 && type==0x8c3b)||(f.gl==0x8059 && external==0x1908 && type==0x8368))source_bytes=4;
 else if((f.gl==0x822d||f.gl==0x822f||f.gl==0x881a) && type==0x1406 && channels==f.bytes/2){convert_half=1;}
 else if(!channels || !unit || source_bytes!=f.bytes)return FGO_UNAVAILABLE;
 uint64_t row=(uint64_t)w*source_bytes,aligned=(row+r->unpack_alignment-1)&~((uint64_t)r->unpack_alignment-1);
 uint64_t pixels=(uint64_t)w*h;if(pixels>SIZE_MAX/d || pixels*d>SIZE_MAX/f.bytes || aligned>SIZE_MAX/h || aligned*h>SIZE_MAX/d)return FGO_INVALID;
 *bytes=pixels*d*f.bytes;uint8_t *data=malloc((size_t)*bytes);if(!data)return FGO_UNAVAILABLE;
 const uint8_t *src=input;for(uint32_t z=0;z<d;++z){for(uint32_t y=0;y<h;++y){for(uint32_t x=0;x<w;++x){const uint8_t *p=src+((uint64_t)z*h+y)*aligned+(uint64_t)x*source_bytes;uint8_t *to=data+(((uint64_t)z*h+y)*w+x)*f.bytes;
  if(packed4444){uint16_t v;memcpy(&v,p,2);uint16_t packed=(uint16_t)(((v>>8)&15)<<12|((v>>4)&15)<<8|(v&15)<<4|(v>>12));memcpy(to,&packed,2);}
  else if(convert_half){for(unsigned i=0;i<channels;++i){unsigned component=external==0x80e1&&i<3?2-i:i;float value;memcpy(&value,p+4*component,4);uint16_t v=half(value);memcpy(to+2*i,&v,2);}}
  else{memcpy(to,p,f.bytes);if(external==0x80e1 && channels==4){for(unsigned i=0;i<unit;++i){uint8_t v=to[i];to[i]=to[2*unit+i];to[2*unit+i]=v;}}}
 }}}
 *out=data;return FGO_OK;
}
static fgo_status upload(fgo_vk_guest_resources *r,Texture *t,const fgo_stream_args *a,int three,int compressed){
 if(!t||!t->storage)return FGO_INVALID;Storage *s=t->storage;uint32_t level=(uint32_t)a->i[1],x=(uint32_t)a->i[2],y=(uint32_t)a->i[3],z=three?(uint32_t)a->i[4]:0,w=(uint32_t)a->i[three?5:4],h=(uint32_t)a->i[three?6:5],d=three?(uint32_t)a->i[7]:1;
 if(level>=t->levels)return FGO_INVALID;uint32_t ml=t->level+level,mw=mip(s->width,ml),mh=mip(s->height,ml),md=t->target==0x806f?mip(s->depth,ml):t->layers;
 if(!w||!h||!d||x>mw||w>mw-x||y>mh||h>mh-y||z>md||d>md-z)return FGO_INVALID;
 uint64_t bytes=0;uint8_t *converted=NULL;const void *data=NULL;fgo_status status;
 if(compressed){uint32_t gl=(uint32_t)a->i[three?8:6],size=(uint32_t)a->i[three?9:7];data=(void*)(uintptr_t)a->i[three?10:8];
  if(s->format.block!=4 || gl!=t->format.gl || !data || x%4||y%4 || (w%4&&x+w!=mw)||(h%4&&y+h!=mh))return FGO_INVALID;
  bytes=((uint64_t)w+3)/4*((h+3)/4)*d*s->format.bytes;if(bytes!=size)return FGO_INVALID;
 }else{status=pixel_data(r,t->format,(uint32_t)a->i[three?8:6],(uint32_t)a->i[three?9:7],w,h,d,(void*)(uintptr_t)a->i[three?10:8],&converted,&bytes);if(status)return status;data=converted;}
 status=sync_queue(r);if(status){free(converted);return status;}
 VkBufferCreateInfo b={0};b.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;b.size=bytes;b.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;b.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 status=error(r,r->CreateBuffer(r->env.device,&b,NULL,&r->staging),"texture upload staging buffer");VkMemoryRequirements req;
 if(!status){r->GetBufferMemoryRequirements(r->env.device,r->staging,&req);status=allocation(r,req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,&r->staging_memory);}
 if(!status)status=error(r,r->BindBufferMemory(r->env.device,r->staging,r->staging_memory,0),"bind texture upload staging");void *mapped=NULL;
 if(!status)status=error(r,r->MapMemory(r->env.device,r->staging_memory,0,VK_WHOLE_SIZE,0,&mapped),"map texture upload staging");
 if(!status){memcpy(mapped,data,(size_t)bytes);r->UnmapMemory(r->env.device,r->staging_memory);}free(converted);
 if(!status)status=begin(r);
 if(!status){barrier(r,s,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy copy={0};copy.imageSubresource=(VkImageSubresourceLayers){t->format.aspect,ml,t->target==0x806f?0:t->layer+z,t->target==0x806f?1:d};copy.imageOffset=(VkOffset3D){(int32_t)x,(int32_t)y,t->target==0x806f?(int32_t)z:0};copy.imageExtent=(VkExtent3D){w,h,t->target==0x806f?d:1};
  r->CmdCopyBufferToImage(r->command,r->staging,s->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);barrier(r,s,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);status=submit(r);
 }if(!r->pending)free_staging(r);if(!status){++r->stats.uploads;r->stats.uploaded_bytes+=bytes;}return status;
}
static float float_bits(uint64_t x){float f;uint32_t low=(uint32_t)x;memcpy(&f,&low,4);return f;}
static VkSamplerAddressMode wrap(uint32_t x){return x==0x2901?VK_SAMPLER_ADDRESS_MODE_REPEAT:x==0x8370?VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT:x==0x812f?VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE:VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;}
static fgo_status build_sampler(fgo_vk_guest_resources *r,Sampler *s){
 if(!isfinite(s->anisotropy) || s->anisotropy<1 || (s->min!=0x2600&&s->min!=0x2601&&s->min!=0x2700&&s->min!=0x2701&&s->min!=0x2702&&s->min!=0x2703) || (s->mag!=0x2600&&s->mag!=0x2601) || (s->compare_mode!=0&&s->compare_mode!=0x884e))return FGO_UNAVAILABLE;
 if(s->anisotropy>1 && (!r->env.enabled_features.samplerAnisotropy || s->anisotropy>r->env.properties.limits.maxSamplerAnisotropy))return FGO_UNAVAILABLE;
 if(!isfinite(s->min_lod)||!isfinite(s->max_lod)||!isfinite(s->bias)||s->min_lod>s->max_lod || fabsf(s->bias)>r->env.properties.limits.maxSamplerLodBias)return FGO_INVALID;
 VkBorderColor border=VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
 if(s->border[0]==0 && s->border[1]==0 && s->border[2]==0 && s->border[3]==1)border=VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
 else if(s->border[0]==1 && s->border[1]==1 && s->border[2]==1 && s->border[3]==1)border=VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
 else if(s->border[0]!=0 || s->border[1]!=0 || s->border[2]!=0 || s->border[3]!=0)return FGO_UNAVAILABLE;
 VkSamplerCreateInfo i={0};i.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;i.magFilter=s->mag==0x2600?VK_FILTER_NEAREST:VK_FILTER_LINEAR;i.minFilter=s->min==0x2600||s->min==0x2700||s->min==0x2702?VK_FILTER_NEAREST:VK_FILTER_LINEAR;i.mipmapMode=s->min==0x2702||s->min==0x2703?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;
 for(unsigned k=0;k<3;++k)if(s->wrap[k]!=0x2901 && s->wrap[k]!=0x8370 && s->wrap[k]!=0x812f && s->wrap[k]!=0x812d)return FGO_UNAVAILABLE;
 i.addressModeU=wrap(s->wrap[0]);i.addressModeV=wrap(s->wrap[1]);i.addressModeW=wrap(s->wrap[2]);i.anisotropyEnable=s->anisotropy>1;i.maxAnisotropy=s->anisotropy;i.minLod=(s->min==0x2600||s->min==0x2601)?0:s->min_lod;i.maxLod=(s->min==0x2600 || s->min==0x2601)?0:s->max_lod;i.mipLodBias=s->bias;i.compareEnable=s->compare_mode==0x884e;i.compareOp=(VkCompareOp)(s->compare-0x200);i.borderColor=border;
 VkSampler made=VK_NULL_HANDLE;fgo_status status=error(r,r->CreateSampler(r->env.device,&i,NULL,&made),"native texture sampler");if(status)return status;
 ++r->stats.native_samplers_created;if(s->handle){r->DestroySampler(r->env.device,s->handle,NULL);++r->stats.native_samplers_released;}s->handle=made;return FGO_OK;
}
static void sampler_default(Sampler *s){s->alive=s->refs=1;s->min=0x2702;s->mag=0x2601;s->compare=0x203;s->anisotropy=1;s->max_lod=1000;s->wrap[0]=s->wrap[1]=s->wrap[2]=0x2901;}
static fgo_status sampler_parameter(fgo_vk_guest_resources *r,Sampler *s,const char *name,const fgo_stream_args *a){
 uint32_t p=(uint32_t)a->i[1],v=(uint32_t)a->i[2];Sampler next=*s;
 if(strstr(name,"Parameteri")){if(p==0x2801)next.min=v;else if(p==0x2800)next.mag=v;else if(p==0x2802)next.wrap[0]=v;else if(p==0x2803)next.wrap[1]=v;else if(p==0x8072)next.wrap[2]=v;else if(p==0x884c)next.compare_mode=v;else if(p==0x884d && v>=0x200 && v<=0x207)next.compare=v;else return FGO_UNAVAILABLE;}
 else if(strstr(name,"Parameterfv")){if(p!=0x1004||!a->i[2])return FGO_UNAVAILABLE;memcpy(next.border,(void*)(uintptr_t)a->i[2],16);}
 else{float f=float_bits(a->x[2]);if(p==0x84fe)next.anisotropy=f;else if(p==0x813a)next.min_lod=f;else if(p==0x813b)next.max_lod=f;else if(p==0x8501)next.bias=f;else return FGO_UNAVAILABLE;}
 fgo_status status=sync_queue(r);if(status)return status;status=build_sampler(r,&next);if(!status)*s=next;return status;
}
static fgo_status build_target(fgo_vk_guest_resources *r,Target *t){
 if(!t)return FGO_INVALID;if(t->built)return FGO_OK;
 /* Clear any views left by an earlier failed build before creating replacements. */
 invalidate_target(r,t);
 VkAttachmentDescription description[4]={{0}};VkImageView views[4]={0};VkAttachmentReference colors[3],depth={VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_GENERAL};
 uint32_t count=0,width=UINT_MAX,height=UINT_MAX,layers=UINT_MAX;
 for(unsigned k=0;k<4;++k){Attachment *a=&t->attachment[k];if(!a->storage)continue;Storage *s=a->storage;
  const VkImageUsageFlags usage=k==3?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;if(!(s->usage&usage)){invalidate_target(r,t);return FGO_UNAVAILABLE;}
  uint32_t w=mip(s->width,a->mip),h=mip(s->height,a->mip);if(w<width)width=w;if(h<height)height=h;if(a->layers<layers)layers=a->layers;
  VkImageViewCreateInfo v={0};v.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;v.image=s->image;v.format=a->format.vk;v.viewType=a->layers>1?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
  v.subresourceRange=(VkImageSubresourceRange){a->format.aspect,a->mip,1,a->layer,a->layers};
  fgo_status status=error(r,r->CreateImageView(r->env.device,&v,NULL,&a->view),"framebuffer independent attachment view");if(status){invalidate_target(r,t);return status;}++r->stats.views_created;
  views[count]=a->view;VkAttachmentDescription *d=&description[count];d->format=a->format.vk;d->samples=VK_SAMPLE_COUNT_1_BIT;d->loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;d->storeOp=VK_ATTACHMENT_STORE_OP_STORE;d->stencilLoadOp=(a->format.aspect&VK_IMAGE_ASPECT_STENCIL_BIT)?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_DONT_CARE;d->stencilStoreOp=(a->format.aspect&VK_IMAGE_ASPECT_STENCIL_BIT)?VK_ATTACHMENT_STORE_OP_STORE:VK_ATTACHMENT_STORE_OP_DONT_CARE;d->initialLayout=d->finalLayout=VK_IMAGE_LAYOUT_GENERAL;
  if(k==3)depth.attachment=count;++count;
 }
 if(!count || !width || !height || !layers){invalidate_target(r,t);return FGO_UNAVAILABLE;}
 /* OpenGL4.5 framebuffer completeness does not require selected draw/read
    buffers to have images. Preserve each logical draw location, mapping an
    absent color attachment to Vulkan UNUSED (writes discarded). Reached
    c076d0 checks a layered D32 target before setting its draw buffers.
    Rules: wikis.khronos.org/opengl/Empty_FBO (GL4.1/ARB_ES2_compatibility);
    docs.vulkan.org/spec/latest/chapters/renderpass.html (UNUSED references). */
 for(unsigned k=0;k<t->draw_count;++k){uint32_t slot=t->draw[k];colors[k]=(VkAttachmentReference){VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_GENERAL};if(slot==UINT_MAX)continue;if(slot>=3){invalidate_target(r,t);return FGO_UNAVAILABLE;}if(!t->attachment[slot].storage)continue;uint32_t index=0;for(uint32_t j=0;j<slot;++j)if(t->attachment[j].storage)++index;colors[k].attachment=index;}
 VkSubpassDescription sub={0};sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=t->draw_count;sub.pColorAttachments=t->draw_count?colors:NULL;sub.pDepthStencilAttachment=depth.attachment==VK_ATTACHMENT_UNUSED?NULL:&depth;
 VkSubpassDependency dep[2]={{0}};dep[0].srcSubpass=VK_SUBPASS_EXTERNAL;dep[0].dstSubpass=0;dep[1].srcSubpass=0;dep[1].dstSubpass=VK_SUBPASS_EXTERNAL;
 for(unsigned k=0;k<2;++k){dep[k].srcStageMask=dep[k].dstStageMask=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;dep[k].srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;dep[k].dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;}
 VkRenderPassCreateInfo pass={0};pass.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;pass.attachmentCount=count;pass.pAttachments=description;pass.subpassCount=1;pass.pSubpasses=&sub;pass.dependencyCount=2;pass.pDependencies=dep;
 fgo_status status=error(r,r->CreateRenderPass(r->env.device,&pass,NULL,&t->render),"native guest render-target pass");
 VkFramebufferCreateInfo f={0};f.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;f.renderPass=t->render;f.attachmentCount=count;f.pAttachments=views;f.width=width;f.height=height;f.layers=layers;
 if(!status)status=error(r,r->CreateFramebuffer(r->env.device,&f,NULL,&t->framebuffer),"native guest framebuffer");
 if(status){invalidate_target(r,t);return status;}++r->stats.framebuffers_created;t->width=width;t->height=height;t->layers=layers;t->built=1;if(t->attachment[3].storage&&!t->depth_counted){t->depth_counted=1;++r->stats.depth_targets;}return FGO_OK;
}
static fgo_status copy_image(fgo_vk_guest_resources *r,const fgo_stream_args *a){
 Texture *src=texture(r,(uint32_t)a->i[0]),*dst=texture(r,(uint32_t)a->i[6]);uint32_t sl=(uint32_t)a->i[2],dl=(uint32_t)a->i[8],w=(uint32_t)a->i[12],h=(uint32_t)a->i[13],d=(uint32_t)a->i[14];
 if(!src||!dst||!src->storage||!dst->storage||!w||!h||!d||sl>=src->levels||dl>=dst->levels)return FGO_INVALID;
 if((uint32_t)a->i[1]!=src->target||(uint32_t)a->i[7]!=dst->target||src->format.vk!=dst->format.vk||src->format.aspect!=dst->format.aspect)return FGO_UNAVAILABLE;
 if(src->format.aspect==(VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT))return FGO_UNAVAILABLE;
 uint32_t sx=(uint32_t)a->i[3],sy=(uint32_t)a->i[4],sz=(uint32_t)a->i[5],dx=(uint32_t)a->i[9],dy=(uint32_t)a->i[10],dz=(uint32_t)a->i[11];sl+=src->level;dl+=dst->level;
 const uint32_t maxs[3]={mip(src->storage->width,sl),mip(src->storage->height,sl),src->target==0x806f?mip(src->storage->depth,sl):src->layers};
 const uint32_t maxd[3]={mip(dst->storage->width,dl),mip(dst->storage->height,dl),dst->target==0x806f?mip(dst->storage->depth,dl):dst->layers};
 if(sx>maxs[0]||w>maxs[0]-sx||sy>maxs[1]||h>maxs[1]-sy||sz>maxs[2]||d>maxs[2]-sz||dx>maxd[0]||w>maxd[0]-dx||dy>maxd[1]||h>maxd[1]-dy||dz>maxd[2]||d>maxd[2]-dz)return FGO_INVALID;
 if(src->storage==dst->storage && sl==dl && sx<dx+w&&dx<sx+w&&sy<dy+h&&dy<sy+h&&sz<dz+d&&dz<sz+d)return FGO_INVALID;
 if(src->format.block>1 && (sx%4||sy%4||dx%4||dy%4||(w%4&&(sx+w!=maxs[0]||dx+w!=maxd[0]))||(h%4&&(sy+h!=maxs[1]||dy+h!=maxd[1]))))return FGO_INVALID;
 if((src->target==0x806f)!=(dst->target==0x806f))return FGO_UNAVAILABLE;
 fgo_status status=sync_queue(r);if(status)return status;status=begin(r);if(status)return status;
 barrier(r,src->storage,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);barrier(r,dst->storage,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkImageCopy copy={0};copy.srcSubresource=(VkImageSubresourceLayers){src->format.aspect,sl,src->target==0x806f?0:src->layer+sz,src->target==0x806f?1:d};copy.dstSubresource=(VkImageSubresourceLayers){dst->format.aspect,dl,dst->target==0x806f?0:dst->layer+dz,dst->target==0x806f?1:d};copy.srcOffset=(VkOffset3D){(int32_t)sx,(int32_t)sy,src->target==0x806f?(int32_t)sz:0};copy.dstOffset=(VkOffset3D){(int32_t)dx,(int32_t)dy,dst->target==0x806f?(int32_t)dz:0};copy.extent=(VkExtent3D){w,h,src->target==0x806f?d:1};
 r->CmdCopyImage(r->command,src->storage->image,VK_IMAGE_LAYOUT_GENERAL,dst->storage->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);barrier(r,dst->storage,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);status=submit(r);if(!status)++r->stats.copies;return status;
}
static fgo_status clear_image(fgo_vk_guest_resources *r,const fgo_stream_args *a){
 Texture *t=texture(r,(uint32_t)a->i[0]);uint32_t level=(uint32_t)a->i[1],external=(uint32_t)a->i[2],type=(uint32_t)a->i[3];if(!t||!t->storage||level>=t->levels)return FGO_INVALID;if(t->format.block>1)return FGO_UNAVAILABLE;
 VkClearColorValue color={{0}};VkClearDepthStencilValue depth={0,0};const void *input=(void*)(uintptr_t)a->i[4];
 int integer=t->format.gl==0x8235||t->format.gl==0x8236||t->format.gl==0x823b;
 if(integer){if((t->format.gl==0x8236&&type!=0x1405)||(t->format.gl!=0x8236&&type!=0x1404))return FGO_UNAVAILABLE;}
 else if(type==0x1404||type==0x1405)return FGO_UNAVAILABLE;
 if(t->format.aspect&VK_IMAGE_ASPECT_DEPTH_BIT){if(external!=0x1902||type!=0x1406||t->format.aspect&VK_IMAGE_ASPECT_STENCIL_BIT)return FGO_UNAVAILABLE;if(input)memcpy(&depth.depth,input,4);}
 else if(type==0x1406){unsigned n=external==0x1908?4:external==0x8227?2:external==0x1903?1:0;if(!n)return FGO_UNAVAILABLE;if(input)memcpy(color.float32,input,n*4);}
 else if(type==0x1401){unsigned n=external==0x1908?4:external==0x8227?2:external==0x1903?1:0;if(!n)return FGO_UNAVAILABLE;if(input)for(unsigned k=0;k<n;++k)color.float32[k]=((const uint8_t*)input)[k]/255.f;}
 else if((type==0x1404||type==0x1405)&&(external==0x8d94||external==0x8228||external==0x8d99)){unsigned n=external==0x8d94?1:external==0x8228?2:4;if(input)memcpy(color.uint32,input,n*4);}
 else return FGO_UNAVAILABLE;
 fgo_status status=sync_queue(r);if(status)return status;status=begin(r);if(status)return status;barrier(r,t->storage,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkImageSubresourceRange range={t->format.aspect,t->level+level,1,t->layer,t->layers};
 if(t->format.aspect&VK_IMAGE_ASPECT_DEPTH_BIT)r->CmdClearDepthStencilImage(r->command,t->storage->image,VK_IMAGE_LAYOUT_GENERAL,&depth,1,&range);else r->CmdClearColorImage(r->command,t->storage->image,VK_IMAGE_LAYOUT_GENERAL,&color,1,&range);
 barrier(r,t->storage,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);status=submit(r);if(!status)++r->stats.clears;return status;
}
static fgo_status texture_buffer(fgo_vk_guest_resources *r,const fgo_stream_args *a,int ranged){
 Texture *t=texture(r,(uint32_t)a->i[0]);const Format *f=format((uint32_t)a->i[1]);fgo_id id=(fgo_id)a->i[2];
 if(!t||t->storage||t->refs>1)return FGO_INVALID;
 if(t->target!=0x8c2a&&t->target!=0)return FGO_INVALID;
 if(!f || f->block!=1 || f->aspect!=VK_IMAGE_ASPECT_COLOR_BIT || !r->env.buffer_native)return FGO_UNAVAILABLE;
 fgo_status status=sync_queue(r);if(status)return status;
 VkBuffer native=VK_NULL_HANDLE;uint64_t bytes=0;VkBufferUsageFlags usage=0;VkBufferView made=VK_NULL_HANDLE;
 if(id){
  status=r->env.buffer_native(r->env.user,r->device,id,&native,&bytes,&usage);if(status)return status;
  if(!native || !(usage&VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT))return FGO_UNAVAILABLE;
  uint64_t offset=ranged?a->i[3]:0,range=ranged?a->i[4]:bytes;
  if(!range||offset>bytes||range>bytes-offset || offset%f->bytes || range%f->bytes)return FGO_INVALID;
  uint64_t align=r->env.properties.limits.minTexelBufferOffsetAlignment;
  if((align&&offset%align) || range/f->bytes>r->env.properties.limits.maxTexelBufferElements)return FGO_UNAVAILABLE;
  VkFormatProperties properties;r->env.get_format_properties(r->env.physical,f->vk,&properties);
  if(!(properties.bufferFeatures&VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT))return FGO_UNAVAILABLE;
  status=fgo_resource_retain(r->device,id);if(status)return status;
  VkBufferViewCreateInfo b={0};b.sType=VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;b.buffer=native;b.format=f->vk;b.offset=offset;b.range=range;
  status=error(r,r->CreateBufferView(r->env.device,&b,NULL,&made),"native texel-buffer view");
  if(status){fgo_resource_release(r->device,id);return status;}++r->stats.buffer_views_created;
 }
 if(t->buffer_view){r->DestroyBufferView(r->env.device,t->buffer_view,NULL);++r->stats.buffer_views_released;}
 if(t->buffer){status=fgo_resource_release(r->device,t->buffer);if(status){if(made){r->DestroyBufferView(r->env.device,made,NULL);++r->stats.buffer_views_released;}if(id)fgo_resource_release(r->device,id);t->buffer_view=VK_NULL_HANDLE;return status;}}
 t->buffer=id;t->buffer_view=made;t->format=*f;t->target=0x8c2a;t->levels=t->layers=1;return FGO_OK;
}
static fgo_status bind_image(fgo_vk_guest_resources *r,const fgo_stream_args *a){
 uint32_t unit=(uint32_t)a->i[0],id=(uint32_t)a->i[1],level=(uint32_t)a->i[2],layered=(uint32_t)a->i[3],layer=(uint32_t)a->i[4],access=(uint32_t)a->i[5];
 if(unit>=48||layered>1)return FGO_INVALID;
 ImageBinding fresh={0};Texture *t=id?texture(r,id):NULL;
 if(id){
  const Format *f=format((uint32_t)a->i[6]);if(!t||!t->storage||level>=t->levels)return FGO_INVALID;
  if(!f||f->vk!=t->format.vk||f->aspect!=VK_IMAGE_ASPECT_COLOR_BIT||!(t->storage->usage&VK_IMAGE_USAGE_STORAGE_BIT))return FGO_UNAVAILABLE;
  if(access!=0x88b8&&access!=0x88b9&&access!=0x88ba)return FGO_UNAVAILABLE;
  if(t->target==0x806f && !layered)return FGO_UNAVAILABLE; /* 3D slice storage ABI not yet reached. */
  uint32_t layers=layered?t->layers:1;if(!layered&&layer>=t->layers)return FGO_INVALID;
  VkImageViewCreateInfo v={0};v.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;v.image=t->storage->image;v.format=f->vk;
  v.viewType=t->target==0x806f?VK_IMAGE_VIEW_TYPE_3D:layers>1?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
  v.subresourceRange=(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT,t->level+level,1,t->layer+(layered?0:layer),layers};
  fresh.storage=t->storage;fresh.format=f->vk;fresh.access=access;fresh.level=level;fresh.layer=layer;fresh.layered=layered;fresh.texture=id;
  fgo_status status=error(r,r->CreateImageView(r->env.device,&v,NULL,&fresh.view),"native storage-image binding");if(status)return status;++r->stats.views_created;++fresh.storage->refs;
 }
 fgo_status status=sync_queue(r);if(status){release_image_binding(r,&fresh);return status;}
 release_image_binding(r,&r->images[unit]);r->images[unit]=fresh;return FGO_OK;
}
fgo_status fgo_vk_guest_resources_open(const fgo_vk_guest_environment *e,fgo_device *device,fgo_vk_guest_resources **out){
 if(!e || !device || !out || e->version!=1 || !e->device || !e->queue || !e->owner_thread || !e->owner_thread(e->user) || !e->get_device_proc || !e->get_format_properties)return FGO_INVALID;*out=NULL;
 fgo_vk_guest_resources *r=calloc(1,sizeof *r);if(!r)return FGO_UNAVAILABLE;r->env=*e;r->device=device;r->unpack_alignment=4;r->generation=atomic_fetch_add(&generation,1);if(!r->generation){free(r);return FGO_UNAVAILABLE;}
#define LOAD(n) r->n=(PFN_vk##n)e->get_device_proc(e->device,"vk" #n);if(!r->n){free(r);return FGO_UNAVAILABLE;}
 FUNCTIONS(LOAD)
#undef LOAD
 VkCommandPoolCreateInfo p={0};p.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;p.queueFamilyIndex=e->queue_family;
 fgo_status s=error(r,r->CreateCommandPool(e->device,&p,NULL,&r->pool),"resource command pool");
 VkCommandBufferAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;a.commandPool=r->pool;a.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;a.commandBufferCount=1;
 if(!s)s=error(r,r->AllocateCommandBuffers(e->device,&a,&r->command),"resource command buffer");VkFenceCreateInfo f={0};f.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
 if(!s)s=error(r,r->CreateFence(e->device,&f,NULL,&r->fence),"resource command fence");if(s){if(r->pool)r->DestroyCommandPool(e->device,r->pool,NULL);free(r);return s;}*out=r;return FGO_OK;
}
fgo_status fgo_vk_guest_resources_stats(fgo_vk_guest_resources *r,fgo_vk_guest_resource_stats *out){if(!owner(r)||!out)return FGO_INVALID;*out=r->stats;return FGO_OK;}
fgo_status fgo_vk_guest_resources_texture(fgo_vk_guest_resources *r,uint32_t id,fgo_vk_guest_texture *out){if(!owner(r)||!out)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;Texture *t=texture(r,id);if(!t || (!t->storage&&!t->buffer_view))return FGO_INVALID;
 Storage *s=t->storage;*out=(fgo_vk_guest_texture){s?s->image:VK_NULL_HANDLE,t->view,t->buffer_view,t->format.vk,VK_IMAGE_LAYOUT_GENERAL,t->format.aspect&VK_IMAGE_ASPECT_DEPTH_BIT?(t->mode==0x1901?VK_IMAGE_ASPECT_STENCIL_BIT:VK_IMAGE_ASPECT_DEPTH_BIT):VK_IMAGE_ASPECT_COLOR_BIT,s?mip(s->width,t->level+t->base):0,s?mip(s->height,t->level+t->base):0,s?mip(s->depth,t->level+t->base):0,t->levels,t->layers,t->target,t->defaults?t->defaults->handle:VK_NULL_HANDLE,s?s->usage:0};return FGO_OK;}
fgo_status fgo_vk_guest_resources_sampler(fgo_vk_guest_resources *r,uint32_t id,VkSampler *out){if(!owner(r)||!out)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;Sampler *s=sampler(r,id);if(!s)return FGO_INVALID;*out=s->handle;return FGO_OK;}
fgo_status fgo_vk_guest_resources_sampler_state(fgo_vk_guest_resources *r,VkSampler handle,uint32_t *compare_enabled,uint32_t *linear_filter){
 if(!owner(r)||!handle||!compare_enabled||!linear_filter)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;Sampler *s=NULL;
 for(uint32_t i=0;i<r->nsamp;++i)if(r->samplers[i].refs&&r->samplers[i].handle==handle)s=&r->samplers[i];
 for(uint32_t i=0;i<r->ntex;++i)if(r->textures[i].refs&&r->textures[i].defaults&&r->textures[i].defaults->handle==handle)s=r->textures[i].defaults;
 if(!s)return FGO_UNAVAILABLE;*compare_enabled=s->compare_mode!=0;*linear_filter=s->mag==0x2601||s->min==0x2601||s->min==0x2701||s->min==0x2702||s->min==0x2703;return FGO_OK;}
fgo_status fgo_vk_guest_resources_target(fgo_vk_guest_resources *r,uint32_t id,fgo_vk_guest_target *out){if(!owner(r)||!out)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;Target *t=target(r,id);fgo_status status=build_target(r,t);if(status)return status;*out=(fgo_vk_guest_target){t->render,t->framebuffer,t->width,t->height,t->layers,t->draw_count,t->attachment[3].storage!=NULL};
 for(uint32_t i=0;i<t->draw_count;++i){uint32_t slot=t->draw[i];if(slot<3&&t->attachment[slot].storage){out->color_formats[i]=t->attachment[slot].format.vk;out->color_images[i]=t->attachment[slot].storage->image;}}
 if(t->attachment[3].storage){out->depth_format=t->attachment[3].format.vk;out->depth_aspect=t->attachment[3].format.aspect;out->depth_image=t->attachment[3].storage->image;}return FGO_OK;}
fgo_status fgo_vk_guest_resources_target_draw_count(fgo_vk_guest_resources *r,uint32_t id,uint32_t *count){
 if(!owner(r)||!count)return FGO_INVALID;Target *t=target(r,id);if(!t)return FGO_INVALID;*count=t->draw_count;return FGO_OK;
}
fgo_status fgo_vk_guest_resources_clear_target(fgo_vk_guest_resources *r,uint32_t id,uint32_t buffer,uint32_t index,const float values[4],uint32_t stencil){
 if(!owner(r)||!values)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;Target *t=target(r,id);if(!t)return FGO_INVALID;
 VkClearAttachment clear={0};if(buffer==0x1800){if(index>=t->draw_count)return FGO_INVALID;uint32_t slot=t->draw[index];if(slot==UINT_MAX)return FGO_OK;if(slot>=3)return FGO_INVALID;if(!t->attachment[slot].storage)return FGO_OK;
  const Format *f=&t->attachment[slot].format;if(f->gl==0x8235||f->gl==0x8236||f->gl==0x823b)return FGO_UNAVAILABLE;clear.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;clear.colorAttachment=index;memcpy(clear.clearValue.color.float32,values,16);
 }else if(buffer==0x1801||buffer==0x84f9){if(index)return FGO_INVALID;if(!t->attachment[3].storage)return FGO_OK;if(!isfinite(values[0]))return FGO_UNAVAILABLE;
  clear.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;if(buffer==0x84f9){if(!(t->attachment[3].format.aspect&VK_IMAGE_ASPECT_STENCIL_BIT))return FGO_UNAVAILABLE;clear.aspectMask|=VK_IMAGE_ASPECT_STENCIL_BIT;}
  clear.clearValue.depthStencil.depth=values[0]<0?0:values[0]>1?1:values[0];clear.clearValue.depthStencil.stencil=stencil;
 }else return FGO_UNAVAILABLE;
 fgo_status status=sync_queue(r);if(status)return status;status=build_target(r,t);if(status)return status;status=begin(r);if(status)return status;
 VkRenderPassBeginInfo pass={0};pass.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;pass.renderPass=t->render;pass.framebuffer=t->framebuffer;pass.renderArea=(VkRect2D){{0,0},{t->width,t->height}};
 r->CmdBeginRenderPass(r->command,&pass,VK_SUBPASS_CONTENTS_INLINE);VkClearRect rect={{{0,0},{t->width,t->height}},0,t->layers};r->CmdClearAttachments(r->command,1,&clear,1,&rect);r->CmdEndRenderPass(r->command);status=submit(r);if(!status)++r->stats.clears;return status;
}
static fgo_status build_default_color(fgo_vk_guest_resources *r){
 Target *t=&r->default_color;if(t->built)return FGO_OK;
 uint32_t w=r->env.surface_width,h=r->env.surface_height;
 const VkPhysicalDeviceLimits *limits=&r->env.properties.limits;
 if(!w||!h||w>limits->maxImageDimension2D||h>limits->maxImageDimension2D||
    w>limits->maxFramebufferWidth||h>limits->maxFramebufferHeight||
    r->env.surface_color_format!=VK_FORMAT_R8G8B8A8_UNORM)return FGO_UNAVAILABLE;
 if(!t->attachment[0].storage){
  VkFormatProperties properties;r->env.get_format_properties(r->env.physical,VK_FORMAT_R8G8B8A8_UNORM,&properties);
  if(!(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT))return FGO_UNAVAILABLE;
  Storage *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;
  s->refs=1;s->format=*format(0x8058);s->width=w;s->height=h;s->depth=s->levels=s->layers=1;s->target=0xde1;
  s->usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  /* Install ownership before any native allocation so every partial path is
     covered by checked close. This is not in the guest texture namespace. */
  t->attachment[0]=(Attachment){s,s->format,0,0,1,VK_NULL_HANDLE};t->draw_count=1;t->draw[0]=0;
  VkImageCreateInfo image={0};image.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;image.imageType=VK_IMAGE_TYPE_2D;
  image.format=s->format.vk;image.extent=(VkExtent3D){w,h,1};image.mipLevels=image.arrayLayers=1;image.samples=VK_SAMPLE_COUNT_1_BIT;
  image.tiling=VK_IMAGE_TILING_OPTIMAL;image.usage=s->usage;image.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
  fgo_status status=error(r,r->CreateImage(r->env.device,&image,NULL,&s->image),"default color image");
  if(!status){++r->stats.images_allocated;VkMemoryRequirements req;r->GetImageMemoryRequirements(r->env.device,s->image,&req);status=allocation(r,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&s->memory);}
  if(!status)status=error(r,r->BindImageMemory(r->env.device,s->image,s->memory,0),"default color backing");
  if(status){release_target(r,t);return status;}
 }
 fgo_status status=build_target(r,t);if(!status)++r->stats.default_color_created;return status;
}
fgo_status fgo_vk_guest_resources_clear_default(fgo_vk_guest_resources *r,uint32_t mask,uint32_t color_mask,uint32_t scissor_enabled,const float color[4]){
 if(!owner(r)||!color)return FGO_INVALID;
 if(r->closing||r->pending||r->failed||mask!=0x4000||color_mask!=15||scissor_enabled)return FGO_UNAVAILABLE;
 for(unsigned i=0;i<4;++i)if(!isfinite(color[i]))return FGO_UNAVAILABLE;
 fgo_status status=sync_queue(r);if(status)return status;status=build_default_color(r);if(status)return status;status=begin(r);if(status)return status;
 Target *t=&r->default_color;Storage *s=t->attachment[0].storage;
 barrier(r,s,r->default_color_initialized?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED,
         r->default_color_initialized?VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT:0,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
 VkRenderPassBeginInfo pass={0};pass.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;pass.renderPass=t->render;pass.framebuffer=t->framebuffer;pass.renderArea=(VkRect2D){{0,0},{t->width,t->height}};
 VkClearAttachment clear={0};clear.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
 for(unsigned i=0;i<4;++i)clear.clearValue.color.float32[i]=color[i]<0?0:color[i]>1?1:color[i];
 VkClearRect rect={{{0,0},{t->width,t->height}},0,1};
 r->CmdBeginRenderPass(r->command,&pass,VK_SUBPASS_CONTENTS_INLINE);r->CmdClearAttachments(r->command,1,&clear,1,&rect);r->CmdEndRenderPass(r->command);
 status=submit(r);if(!status){r->default_color_initialized=1;++r->stats.clears;++r->stats.default_color_clears;}return status;
}
fgo_status fgo_vk_guest_resources_default_color(fgo_vk_guest_resources *r,fgo_vk_guest_texture *out){
 if(!owner(r)||!out)return FGO_INVALID;if(r->closing||r->pending||r->failed||!r->default_color_initialized)return FGO_UNAVAILABLE;
 Target *t=&r->default_color;Storage *s=t->attachment[0].storage;
 *out=(fgo_vk_guest_texture){s->image,t->attachment[0].view,VK_NULL_HANDLE,s->format.vk,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_ASPECT_COLOR_BIT,s->width,s->height,1,1,1,0,VK_NULL_HANDLE,s->usage};return FGO_OK;
}
fgo_status fgo_vk_guest_resources_default_target(fgo_vk_guest_resources *r,fgo_vk_guest_target *out){
 if(!owner(r)||!out)return FGO_INVALID;if(r->closing||r->pending||r->failed||!r->default_color_initialized)return FGO_UNAVAILABLE;
 Target *t=&r->default_color;if(!t->built||!t->framebuffer||!t->render||!t->attachment[0].storage)return FGO_UNAVAILABLE;
 memset(out,0,sizeof *out);out->render_pass=t->render;out->framebuffer=t->framebuffer;out->width=t->width;out->height=t->height;out->layers=1;out->color_count=1;
 out->color_formats[0]=t->attachment[0].format.vk;out->color_images[0]=t->attachment[0].storage->image;return FGO_OK;
}
fgo_status fgo_vk_guest_resources_binding(fgo_vk_guest_resources *r,uint32_t unit,uint32_t texture_target,uint32_t *tex,uint32_t *samp){if(!owner(r)||unit>=48||!tex||!samp)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;int k=target_index(texture_target);if(k<0)return FGO_UNAVAILABLE;*tex=r->unit_tex[unit][k];*samp=r->unit_sampler[unit];return FGO_OK;}
fgo_status fgo_vk_guest_resources_image_binding(fgo_vk_guest_resources *r,uint32_t unit,fgo_vk_guest_image_binding *out){if(!owner(r)||unit>=48||!out)return FGO_INVALID;if(r->closing)return FGO_UNAVAILABLE;ImageBinding *b=&r->images[unit];if(!b->storage||!b->view)return FGO_UNAVAILABLE;*out=(fgo_vk_guest_image_binding){b->storage->image,b->view,b->format,VK_IMAGE_LAYOUT_GENERAL,b->access,b->level,b->layer,b->layered};return FGO_OK;}
static fgo_status call(fgo_vk_guest_resources *r,const char *name,const fgo_stream_args *a,uint64_t *result,uint32_t *handled){
 uint32_t id=(uint32_t)a->i[0];*handled=1;
 if(!strcmp(name,"glTextureBuffer")||!strcmp(name,"glTextureBufferRange"))return texture_buffer(r,a,!strcmp(name,"glTextureBufferRange"));
 if(!strcmp(name,"glBindImageTexture"))return bind_image(r,a);
 if(!strcmp(name,"glCopyImageSubData"))return copy_image(r,a);
 if(!strcmp(name,"glClearTexImage"))return clear_image(r,a);
 if(!strcmp(name,"glMemoryBarrier")){
  if(id!=UINT_MAX&&(id&~0xffffu))return FGO_UNAVAILABLE;fgo_status status=sync_queue(r);if(status)return status;status=begin(r);if(status)return status;
  VkMemoryBarrier b={0};b.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER;b.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;b.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
  r->CmdPipelineBarrier(r->command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,1,&b,0,NULL,0,NULL);++r->stats.barriers;return submit(r);
 }
 if(!strcmp(name,"glBindSampler")){uint32_t value=(uint32_t)a->i[1];if(id>=48||(value&&!sampler(r,value)))return FGO_INVALID;r->unit_sampler[id]=value;return FGO_OK;}
 if(!strcmp(name,"glBindMultiTextureEXT")){
  uint32_t kind=(uint32_t)a->i[1],value=(uint32_t)a->i[2];int k=target_index(kind);Texture *t=value?texture(r,value):NULL;
  if(id<0x84c0 || id-0x84c0>=48 || k<0 || (value&&(!t||t->target!=kind)))return FGO_INVALID;r->unit_tex[id-0x84c0][k]=value;return FGO_OK;
 }
 if(!strcmp(name,"glBindTextures")||!strcmp(name,"glBindSamplers")){
  uint32_t count=(uint32_t)a->i[1];const uint32_t *list=(const uint32_t*)(uintptr_t)a->i[2];if(id>=48 || count>48-id)return FGO_INVALID;
  for(uint32_t i=0;i<count;++i){uint32_t value=list?list[i]:0;if(!strcmp(name,"glBindSamplers")){if(value&&!sampler(r,value))return FGO_INVALID;}else if(value&&!texture(r,value))return FGO_INVALID;}
  for(uint32_t i=0;i<count;++i){uint32_t value=list?list[i]:0;if(!strcmp(name,"glBindSamplers"))r->unit_sampler[id+i]=value;else if(!value)memset(r->unit_tex[id+i],0,sizeof r->unit_tex[id+i]);else{Texture *t=texture(r,value);int k=target_index(t->target);if(k<0)return FGO_INVALID;r->unit_tex[id+i][k]=value;}}return FGO_OK;
 }
 if(!strcmp(name,"glCreateFramebuffers")||!strcmp(name,"glGenFramebuffers")){
  uint32_t count=id,*out=(uint32_t*)(uintptr_t)a->i[1];if(!out||!count||count>TARGETS-r->ntarget)return FGO_INVALID;
  for(uint32_t i=0;i<count;++i){Target *t=&r->targets[r->ntarget];t->alive=1;t->draw_count=1;t->draw[0]=0;out[i]=++r->ntarget;++r->stats.targets_created;++r->stats.targets_live;}return FGO_OK;
 }
 if(!strcmp(name,"glNamedFramebufferTexture")||!strcmp(name,"glNamedFramebufferTextureLayer")){
  Target *f=target(r,id);uint32_t point=(uint32_t)a->i[1],tex=(uint32_t)a->i[2],level=(uint32_t)a->i[3],slot=point>=0x8ce0&&point<=0x8ce2?point-0x8ce0:point==0x8d00||point==0x821a?3:UINT_MAX;
  if(!f || slot>3)return FGO_UNAVAILABLE;Texture *t=tex?texture(r,tex):NULL;if(tex&&(!t||!t->storage||level>=t->levels))return FGO_INVALID;
  fgo_status status=sync_queue(r);if(status)return status;invalidate_target(r,f);Attachment fresh={0};
  if(t){fresh.storage=t->storage;fresh.format=t->format;fresh.mip=t->level+level;fresh.layer=t->layer;fresh.layers=t->target==0x806f?mip(t->storage->depth,fresh.mip):t->layers;
   if(!strcmp(name,"glNamedFramebufferTextureLayer")){uint32_t layer=(uint32_t)a->i[4];if(layer>=fresh.layers)return FGO_INVALID;fresh.layer+=layer;fresh.layers=1;}
   if(slot==3){if(!(fresh.format.aspect&VK_IMAGE_ASPECT_DEPTH_BIT))return FGO_INVALID;if(point==0x8d00)fresh.format.aspect=VK_IMAGE_ASPECT_DEPTH_BIT;else if(!(fresh.format.aspect&VK_IMAGE_ASPECT_STENCIL_BIT))return FGO_INVALID;}
   else if(fresh.format.aspect!=VK_IMAGE_ASPECT_COLOR_BIT)return FGO_INVALID;
   ++fresh.storage->refs;
  }
  release_storage(r,f->attachment[slot].storage);f->attachment[slot]=fresh;return FGO_OK;
 }
 if(!strcmp(name,"glNamedFramebufferDrawBuffers")){
  Target *f=target(r,id);uint32_t count=(uint32_t)a->i[1];const uint32_t *list=(const uint32_t*)(uintptr_t)a->i[2];if(!f||count>3||(!list&&count))return FGO_INVALID;
  uint32_t slots[3];for(uint32_t i=0;i<count;++i){slots[i]=list[i]?list[i]-0x8ce0:UINT_MAX;if(slots[i]!=UINT_MAX&&slots[i]>2)return FGO_UNAVAILABLE;}
  fgo_status status=sync_queue(r);if(status)return status;invalidate_target(r,f);f->draw_count=count;memcpy(f->draw,slots,count*sizeof *slots);return FGO_OK;
 }
 if(!strcmp(name,"glCheckNamedFramebufferStatus")){if((uint32_t)a->i[1]!=0x8d40)return FGO_UNAVAILABLE;Target *f=target(r,id);fgo_status status=build_target(r,f);if(status)return status;*result=0x8cd5;return FGO_OK;}
 if(!strcmp(name,"glDeleteFramebuffers")){const uint32_t *list=(const uint32_t*)(uintptr_t)a->i[1];if(!list&&id)return FGO_INVALID;fgo_status status=sync_queue(r);if(status)return status;for(uint32_t i=0;i<id;++i){Target *f=target(r,list[i]);if(f){release_target(r,f);--r->stats.targets_live;}}return FGO_OK;}
 if(!strcmp(name,"glBindFramebuffer")){if(id!=0x8d40&&id!=0x8ca8&&id!=0x8ca9)return FGO_UNAVAILABLE;uint32_t bound=(uint32_t)a->i[1];if(bound&&!target(r,bound))return FGO_INVALID;r->bound_target=bound;return FGO_OK;}
 if(!strcmp(name,"glGetTextureSamplerHandleNV")){
  Texture *t=texture(r,id);Sampler *s=sampler(r,(uint32_t)a->i[1]);if(!t||!s||!t->view)return FGO_INVALID;
  for(uint32_t i=0;i<r->npair;++i)if(r->pairs[i].tex==id&&r->pairs[i].sampler==(uint32_t)a->i[1]){*result=r->pairs[i].token;return FGO_OK;}
  if(r->npair==PAIRS||r->generation>0x00ffffff||t->refs==UINT_MAX||s->refs==UINT_MAX)return FGO_UNAVAILABLE;
  Pair *p=&r->pairs[r->npair];p->tex=id;p->sampler=(uint32_t)a->i[1];p->token=((UINT64_C(0xc7000000)|r->generation)<<32)|(r->npair+1);++t->refs;++s->refs;++r->npair;++r->stats.pairs_created;*result=p->token;return FGO_OK;
 }
 if(!strcmp(name,"glMakeTextureHandleResidentNV")||!strcmp(name,"glMakeTextureHandleNonResidentNV")){
  Pair *p=NULL;for(uint32_t i=0;i<r->npair;++i)if(r->pairs[i].token==a->i[0]){p=&r->pairs[i];break;}if(!p)return FGO_INVALID;
  uint32_t live=!strcmp(name,"glMakeTextureHandleResidentNV");if(p->resident!=live){if(live)++r->stats.pairs_resident;else --r->stats.pairs_resident;p->resident=live;}return FGO_OK;
 }
 if(!strcmp(name,"glCreateTextures") || !strcmp(name,"glGenTextures")){
  int create=!strcmp(name,"glCreateTextures");uint32_t target=create?id:0,count=(uint32_t)a->i[create?1:0];uint32_t *out=(uint32_t*)(uintptr_t)a->i[create?2:1];
  if(!out || !count || count>TEXTURES-r->ntex)return FGO_INVALID;
  if(create && target!=0xde1&&target!=0x806f&&target!=0x8513&&target!=0x8c1a&&target!=0x8c2a)return FGO_UNAVAILABLE;
  for(uint32_t i=0;i<count;++i){Texture *t=&r->textures[r->ntex];t->defaults=calloc(1,sizeof *t->defaults);if(!t->defaults)return FGO_UNAVAILABLE;sampler_default(t->defaults);fgo_status status=build_sampler(r,t->defaults);if(status){free(t->defaults);t->defaults=NULL;return status;}t->alive=t->refs=1;t->target=target;t->max=1000;t->mode=0x1902;out[i]=++r->ntex;++r->stats.textures_created;++r->stats.textures_live;}return FGO_OK;
 }
 if(!strcmp(name,"glTextureStorage2D")||!strcmp(name,"glTextureStorage3D"))return storage(r,texture(r,id),(uint32_t)a->i[1],(uint32_t)a->i[2],(uint32_t)a->i[3],(uint32_t)a->i[4],!strcmp(name,"glTextureStorage3D")?(uint32_t)a->i[5]:1);
 if(!strcmp(name,"glTextureSubImage2D")||!strcmp(name,"glTextureSubImage3D")||!strcmp(name,"glCompressedTextureSubImage2D")||!strcmp(name,"glCompressedTextureSubImage3D"))return upload(r,texture(r,id),a,strstr(name,"3D")!=NULL,strstr(name,"Compressed")!=NULL);
 if(!strcmp(name,"glTextureView")){
  Texture *t=texture(r,id),*src=texture(r,(uint32_t)a->i[2]);const Format *f=format((uint32_t)a->i[3]);uint32_t l=(uint32_t)a->i[4],n=(uint32_t)a->i[5],layer=(uint32_t)a->i[6],layers=(uint32_t)a->i[7];
  if(!t||!src||!src->storage||t->storage||!f||!n||!layers||l>=src->levels||n>src->levels-l||layer>=src->layers||layers>src->layers-layer)return FGO_INVALID;
  if(f->vk!=src->format.vk)return FGO_UNAVAILABLE;
  t->target=(uint32_t)a->i[1];t->storage=src->storage;++t->storage->refs;t->format=*f;t->level=src->level+l;t->levels=n;t->layer=src->layer+layer;t->layers=layers;return rebuild_view(r,t);
 }
 if(!strcmp(name,"glTextureParameteri")||!strcmp(name,"glTextureParameterf")||!strcmp(name,"glTextureParameterfv")){
  Texture *t=texture(r,id);if(!t)return FGO_INVALID;if(t->refs>1)return FGO_UNAVAILABLE;uint32_t p=(uint32_t)a->i[1],v=(uint32_t)a->i[2];
  if(p==0x813c || p==0x813d || p==0x90ea){if(p==0x90ea && v!=0x1901 && v!=0x1902)return FGO_UNAVAILABLE;fgo_status s=sync_queue(r);if(s)return s;uint32_t previous=p==0x813c?t->base:p==0x813d?t->max:t->mode;if(p==0x813c)t->base=v;else if(p==0x813d)t->max=v;else t->mode=v;s=t->storage?rebuild_view(r,t):FGO_OK;if(s){if(p==0x813c)t->base=previous;else if(p==0x813d)t->max=previous;else t->mode=previous;}return s;}
  return sampler_parameter(r,t->defaults,name,a);
 }
 if(!strcmp(name,"glGenSamplers")||!strcmp(name,"glCreateSamplers")){
  uint32_t count=id,*out=(uint32_t*)(uintptr_t)a->i[1];if(!out||!count||count>SAMPLERS-r->nsamp)return FGO_INVALID;
  for(uint32_t i=0;i<count;++i){Sampler *s=&r->samplers[r->nsamp];sampler_default(s);fgo_status st=build_sampler(r,s);if(st)return st;out[i]=++r->nsamp;++r->stats.samplers_created;++r->stats.samplers_live;}return FGO_OK;
 }
 if(!strcmp(name,"glSamplerParameteri")||!strcmp(name,"glSamplerParameterf")||!strcmp(name,"glSamplerParameterfv")){
  Sampler *s=sampler(r,id);if(!s)return FGO_INVALID;if(s->refs>1)return FGO_UNAVAILABLE;return sampler_parameter(r,s,name,a);
 }
 if(!strcmp(name,"glDeleteTextures")||!strcmp(name,"glDeleteSamplers")){
  uint32_t count=id;const uint32_t *names=(const uint32_t*)(uintptr_t)a->i[1];if(!names && count)return FGO_INVALID;fgo_status s=sync_queue(r);if(s)return s;
  for(uint32_t i=0;i<count;++i){if(!strcmp(name,"glDeleteTextures")){Texture *t=texture(r,names[i]);if(t){
   for(unsigned unit=0;unit<48;++unit){for(unsigned kind=0;kind<5;++kind)if(r->unit_tex[unit][kind]==names[i])r->unit_tex[unit][kind]=0;if(r->images[unit].texture==names[i])release_image_binding(r,&r->images[unit]);}
   fgo_status status=release_texture(r,t);if(status)return status;t->alive=0;--r->stats.textures_live;
  }}else{Sampler *x=sampler(r,names[i]);if(x){for(unsigned unit=0;unit<48;++unit){if(r->unit_sampler[unit]==names[i])r->unit_sampler[unit]=0;}x->alive=0;--r->stats.samplers_live;release_sampler(r,x);}}}return FGO_OK;
 }
 if(!strcmp(name,"glPixelStorei")){if(id!=0xcf5 || ((uint32_t)a->i[1]!=1 && (uint32_t)a->i[1]!=2 && (uint32_t)a->i[1]!=4 && (uint32_t)a->i[1]!=8))return FGO_UNAVAILABLE;r->unpack_alignment=(uint32_t)a->i[1];return FGO_OK;}
 *handled=0;(void)result;return FGO_UNAVAILABLE;
}
fgo_status fgo_vk_guest_resources_call(fgo_vk_guest_resources *r,const char *name,const fgo_stream_args *a,uint64_t *result,uint32_t *handled){if(!owner(r)||!name||!a||!result||!handled)return FGO_INVALID;*handled=0;if(r->pending||r->failed||r->closing){*handled=1;++r->stats.unavailable;return FGO_UNAVAILABLE;}fgo_status s=call(r,name,a,result,handled);if(*handled){if(s==FGO_OK)++r->stats.calls;else if(s==FGO_UNAVAILABLE)++r->stats.unavailable;else ++r->stats.errors;}return s;}
fgo_status fgo_vk_guest_resources_handle(fgo_vk_guest_resources *r,uint64_t token,fgo_vk_guest_texture *out,VkSampler *sampler_out,uint32_t *slot){
 if(!owner(r)||!out||!sampler_out||!slot)return FGO_INVALID;
 if(r->closing)return FGO_UNAVAILABLE;
 for(uint32_t i=0;i<r->npair;++i)if(r->pairs[i].token==token){Pair *p=&r->pairs[i];if(!p->resident)return FGO_UNAVAILABLE;
  Texture *t=&r->textures[p->tex-1];Sampler *s=&r->samplers[p->sampler-1];if(!t->refs||!s->refs||!t->storage||!t->view||!s->handle)return FGO_INVALID;
  Storage *image=t->storage;*out=(fgo_vk_guest_texture){image->image,t->view,t->buffer_view,t->format.vk,VK_IMAGE_LAYOUT_GENERAL,t->format.aspect&VK_IMAGE_ASPECT_DEPTH_BIT?(t->mode==0x1901?VK_IMAGE_ASPECT_STENCIL_BIT:VK_IMAGE_ASPECT_DEPTH_BIT):VK_IMAGE_ASPECT_COLOR_BIT,mip(image->width,t->level+t->base),mip(image->height,t->level+t->base),mip(image->depth,t->level+t->base),t->levels,t->layers,t->target,t->defaults?t->defaults->handle:VK_NULL_HANDLE,image->usage};*sampler_out=s->handle;*slot=i;return FGO_OK;
 }
 return FGO_INVALID;
}
fgo_status fgo_vk_guest_resources_handle_identity(fgo_vk_guest_resources *r,uint64_t token,uint32_t *texture_name,uint32_t *sampler_name){
 if(!texture_name||!sampler_name)return FGO_INVALID;
 fgo_vk_guest_texture image={0};VkSampler native_sampler=VK_NULL_HANDLE;uint32_t slot=0;
 fgo_status status=fgo_vk_guest_resources_handle(r,token,&image,&native_sampler,&slot);if(status)return status;
 *texture_name=r->pairs[slot].tex;*sampler_name=r->pairs[slot].sampler;return FGO_OK;
}
fgo_status fgo_vk_guest_resources_close_report(fgo_vk_guest_resources *r,fgo_vk_guest_resource_stats *out){if(!owner(r))return FGO_INVALID;
 r->closing=1;
 if(r->pending){fgo_status s=error(r,r->WaitForFences(r->env.device,1,&r->fence,VK_TRUE,UINT64_C(5000000000)),"retained resource fence");if(s){if(out)*out=r->stats;return s;}r->pending=0;}
 fgo_status status=sync_queue(r);if(status){if(out)*out=r->stats;return status;}free_staging(r);
 if(r->default_color.attachment[0].storage){uint32_t built=r->default_color.built;release_target(r,&r->default_color);r->default_color_initialized=0;if(built)++r->stats.default_color_released;}
 for(uint32_t i=0;i<48;++i)release_image_binding(r,&r->images[i]);
 for(uint32_t i=0;i<r->ntarget;++i)if(r->targets[i].alive){release_target(r,&r->targets[i]);--r->stats.targets_live;}
 for(uint32_t i=0;i<r->npair;++i){Pair *p=&r->pairs[i];if(p->resident){p->resident=0;--r->stats.pairs_resident;}
  if(p->tex){status=release_texture(r,&r->textures[p->tex-1]);if(status){if(out)*out=r->stats;return status;}p->tex=0;}
  if(p->sampler){release_sampler(r,&r->samplers[p->sampler-1]);p->sampler=0;}
 }
 for(uint32_t i=0;i<r->ntex;++i)if(r->textures[i].alive){status=release_texture(r,&r->textures[i]);if(status){if(out)*out=r->stats;return status;}r->textures[i].alive=0;--r->stats.textures_live;}
 for(uint32_t i=0;i<r->nsamp;++i)if(r->samplers[i].alive){r->samplers[i].alive=0;--r->stats.samplers_live;release_sampler(r,&r->samplers[i]);}
 r->DestroyFence(r->env.device,r->fence,NULL);r->DestroyCommandPool(r->env.device,r->pool,NULL);if(out)*out=r->stats;free(r);return FGO_OK;
}
fgo_status fgo_vk_guest_resources_close(fgo_vk_guest_resources *r){return fgo_vk_guest_resources_close_report(r,NULL);}
