/* Narrow actual-depth draw executor. Original uniforms are copied verbatim;
   descriptors resolve actual guest bindings. No canned scene or substitute data. */
#include "guest_vk_draw.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#define LIMIT 128
#define FUNCTIONS(X) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(QueueSubmit) X(QueueWaitIdle) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw)
typedef struct {VkBuffer buffer;VkDeviceMemory memory;} uniform_buffer;
typedef struct {uint32_t stage,texture,sampler,format,aspect,width,height;uint64_t bytes,revision,content;} binding_evidence;
static uint64_t bytes_fingerprint(const uint8_t *bytes,uint64_t count){uint64_t hash=UINT64_C(14695981039346656037);for(uint64_t i=0;i<count;++i){hash^=bytes[i];hash*=UINT64_C(1099511628211);}return hash;}
struct fgo_vk_guest_draws {
 fgo_vk_guest_environment env;fgo_device *device;fgo_vk_guest_draw_stats stats;
#define DECLARE(n) PFN_vk##n n;
 FUNCTIONS(DECLARE)
#undef DECLARE
 VkCommandPool pool;VkCommandBuffer command;VkFence fence;
 VkDescriptorPool descriptors;uniform_buffer uniforms[6];uint32_t nuniforms,pending,failed;
 FILE *trace;
};
static fgo_status native(fgo_vk_guest_draws *g,VkResult v,const char *operation){if(v==VK_SUCCESS)return FGO_OK;char message[160];snprintf(message,sizeof message,"Vulkan guest draw %s: VkResult%d",operation,v);fgo_log(g->env.diagnostics,2,message);return v==VK_TIMEOUT?FGO_UNAVAILABLE:FGO_DRIVER_ERROR;}
static void release_data(fgo_vk_guest_draws *g){
 if(g->descriptors){g->DestroyDescriptorPool(g->env.device,g->descriptors,NULL);g->descriptors=VK_NULL_HANDLE;}
 for(uint32_t i=0;i<g->nuniforms;++i){uniform_buffer *u=&g->uniforms[i];if(u->buffer){g->DestroyBuffer(g->env.device,u->buffer,NULL);++g->stats.uniform_buffers_released;}if(u->memory)g->FreeMemory(g->env.device,u->memory,NULL);memset(u,0,sizeof *u);}g->nuniforms=0;
}
static fgo_status uniform_copy(fgo_vk_guest_draws *g,const fgo_vk_guest_uniform_storage *source,VkDescriptorBufferInfo *out){
 if(g->nuniforms==6||!source->initialized||!source->data||!source->native_descriptor_present||!source->native_byte_count||source->native_byte_count>source->byte_count||source->native_byte_count>g->env.properties.limits.maxUniformBufferRange)return FGO_UNAVAILABLE;
 uniform_buffer *u=&g->uniforms[g->nuniforms++];VkBufferCreateInfo b={0};b.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;b.size=source->native_byte_count;b.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;b.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 fgo_status status=native(g,g->CreateBuffer(g->env.device,&b,NULL,&u->buffer),"uniform buffer");if(u->buffer)++g->stats.uniform_buffers_created;if(status)return status;
 VkMemoryRequirements requirements;g->GetBufferMemoryRequirements(g->env.device,u->buffer,&requirements);uint32_t type;
 for(type=0;type<g->env.memory.memoryTypeCount;++type)if((requirements.memoryTypeBits&(1u<<type))&&(g->env.memory.memoryTypes[type].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))break;
 if(type==g->env.memory.memoryTypeCount)return FGO_UNAVAILABLE;VkMemoryAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;a.allocationSize=requirements.size;a.memoryTypeIndex=type;
 status=native(g,g->AllocateMemory(g->env.device,&a,NULL,&u->memory),"uniform allocation");if(status)return status;
 status=native(g,g->BindBufferMemory(g->env.device,u->buffer,u->memory,0),"uniform backing");if(status)return status;
 void *mapped=NULL;status=native(g,g->MapMemory(g->env.device,u->memory,0,source->native_byte_count,0,&mapped),"uniform map");if(status)return status;memcpy(mapped,source->data,(size_t)source->native_byte_count);g->UnmapMemory(g->env.device,u->memory);
 *out=(VkDescriptorBufferInfo){u->buffer,0,source->native_byte_count};return FGO_OK;
}
static fgo_status sampled(fgo_vk_guest_draws *g,fgo_vk_guest_resources *resources,uint32_t binding,fgo_vk_guest_texture *texture,VkSampler *sampler,binding_evidence *evidence){
 (void)g;uint32_t name=0,sampler_name=0;fgo_status status=fgo_vk_guest_resources_binding(resources,binding,0xde1,&name,&sampler_name);if(status)return status;
 status=fgo_vk_guest_resources_texture(resources,name,texture);if(status)return status;
 if(sampler_name)status=fgo_vk_guest_resources_sampler(resources,sampler_name,sampler);else *sampler=texture->default_sampler;
 if(!status){evidence->texture=name;evidence->sampler=sampler_name;}
 if(status)return status;if(!texture->view||!texture->image||texture->target!=0xde1||texture->layers!=1||!*sampler)return FGO_UNAVAILABLE;return FGO_OK;
}
fgo_status fgo_vk_guest_draws_open(const fgo_vk_guest_environment *e,fgo_device *device,const char *directory,fgo_vk_guest_draws **out){
 if(!e||!device||!directory||!out||!e->owner_thread(e->user))return FGO_INVALID;*out=NULL;fgo_vk_guest_draws *g=calloc(1,sizeof *g);if(!g)return FGO_UNAVAILABLE;g->env=*e;g->device=device;
#define LOAD(n) g->n=(PFN_vk##n)e->get_device_proc(e->device,"vk"#n);if(!g->n){free(g);return FGO_UNAVAILABLE;}
 FUNCTIONS(LOAD)
#undef LOAD
 char path[2304];int n=snprintf(path,sizeof path,"%s/vk-draws.tsv",directory);if(n<1||(size_t)n>=sizeof path){free(g);return FGO_INVALID;}g->trace=fopen(path,"wb");if(!g->trace){free(g);return FGO_IO_ERROR;}
 fprintf(g->trace,"program\ttarget\tmode\tfirst\tcount\tinstances\twidth\theight\tdescriptors\tviewportX\tviewportY\tviewportW\tviewportH\tsubmitted\tcompleted\tpipelineKey\tdepthFormat\tsubmitVkResult\twaitVkResult\n");
 VkCommandPoolCreateInfo p={0};p.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;p.queueFamilyIndex=e->queue_family;
 fgo_status status=native(g,g->CreateCommandPool(e->device,&p,NULL,&g->pool),"command pool");VkCommandBufferAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;a.commandPool=g->pool;a.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;a.commandBufferCount=1;
 if(!status)status=native(g,g->AllocateCommandBuffers(e->device,&a,&g->command),"command buffer");VkFenceCreateInfo f={0};f.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;if(!status)status=native(g,g->CreateFence(e->device,&f,NULL,&g->fence),"fence");
 if(status){if(g->fence)g->DestroyFence(e->device,g->fence,NULL);if(g->pool)g->DestroyCommandPool(e->device,g->pool,NULL);fclose(g->trace);free(g);return status;}*out=g;return FGO_OK;
}
fgo_status fgo_vk_guest_draws_execute(fgo_vk_guest_draws *g,fgo_vk_guest_resources *resources,fgo_vk_guest_shaders *shaders,fgo_vk_guest_pipelines *pipelines,const fgo_vk_guest_draw_request *request){
 if(!g||!resources||!shaders||!pipelines||!request||!g->env.owner_thread(g->env.user))return FGO_INVALID;++g->stats.requested;
 if(g->failed||g->pending||request->mode!=4||request->first||request->count!=3||request->instances!=1||!request->program||!request->target)return FGO_UNAVAILABLE;
 /* Current actual contract: no attributes/indices, no cull/blend/scissor/stencil,
    ZERO_TO_ONE depth. Other renderer work remains an explicit future gate. */
 if(request->pipeline.clip_origin!=0x8ca1||request->pipeline.clip_depth!=0x935f||request->pipeline.validation_only||(request->pipeline.capabilities&((1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)|(1u<<9)))||request->pipeline.color_mask||request->pipeline.depth_function!=0x207||request->pipeline.depth_write!=1)return FGO_UNAVAILABLE;
 fgo_vk_guest_target target={0};fgo_status status=fgo_vk_guest_resources_target(resources,request->target,&target);if(status)return status;
 if(target.layers!=1||target.color_count||target.depth_format!=VK_FORMAT_D32_SFLOAT)return FGO_UNAVAILABLE;
 const VkPhysicalDeviceLimits *limits=&g->env.properties.limits;int32_t vx=request->viewport[0],vy=request->viewport[1],vw=request->viewport[2],vh=request->viewport[3];
 double bottom=vy,top=(double)vy+vh;
 if(vw<=0||vh<=0||(uint32_t)vw>limits->maxViewportDimensions[0]||(uint32_t)vh>limits->maxViewportDimensions[1]||vx<limits->viewportBoundsRange[0]||(double)vx+vw>limits->viewportBoundsRange[1]||bottom<limits->viewportBoundsRange[0]||top>limits->viewportBoundsRange[1])return FGO_UNAVAILABLE;
 VkPipelineShaderStageCreateInfo stages[6];const char *paths[6];uint32_t count=0,path_count=0;
 status=fgo_vk_guest_shaders_stages(shaders,request->program,stages,6,&count);if(!status)status=fgo_vk_guest_shaders_layouts(shaders,request->program,paths,6,&path_count);if(status||count!=path_count)return status?status:FGO_INVALID;
 fgo_vk_guest_pipeline_receipt receipt={0};status=fgo_vk_guest_pipelines_prepare_draw(pipelines,request->program,stages,count,paths,&request->pipeline,&target,&receipt);if(status)return status;
 if(!receipt.draw_ready||receipt.validation_only||receipt.bind_point!=VK_PIPELINE_BIND_POINT_GRAPHICS||receipt.binding_count>LIMIT)return FGO_INVALID;
 VkDescriptorPoolSize sizes[8]={{0}};uint32_t totals[8]={0};for(uint32_t i=0;i<receipt.binding_count;++i){const fgo_vk_guest_pipeline_binding *b=&receipt.bindings[i];if(b->type>7||b->count!=1||b->set>=4)return FGO_UNAVAILABLE;totals[b->type]+=b->count;}
 uint32_t nsizes=0;for(uint32_t i=0;i<8;++i)if(totals[i])sizes[nsizes++]=(VkDescriptorPoolSize){(VkDescriptorType)i,totals[i]};
 VkDescriptorPoolCreateInfo dp={0};dp.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;dp.maxSets=4;dp.poolSizeCount=nsizes;dp.pPoolSizes=sizes;status=native(g,g->CreateDescriptorPool(g->env.device,&dp,NULL,&g->descriptors),"descriptor pool");if(status)goto failed;
 VkDescriptorSet sets[4];VkDescriptorSetAllocateInfo da={0};da.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;da.descriptorPool=g->descriptors;da.descriptorSetCount=4;da.pSetLayouts=receipt.descriptor_layouts;status=native(g,g->AllocateDescriptorSets(g->env.device,&da,sets),"descriptor sets");if(status)goto failed;
 VkWriteDescriptorSet writes[LIMIT];VkDescriptorBufferInfo buffers[LIMIT];VkDescriptorImageInfo images[LIMIT];binding_evidence evidence[LIMIT]={{0}};memset(writes,0,sizeof writes);
 for(uint32_t i=0;i<receipt.binding_count;++i){const fgo_vk_guest_pipeline_binding *b=&receipt.bindings[i];VkWriteDescriptorSet *w=&writes[i];w->sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w->dstSet=sets[b->set];w->dstBinding=b->binding;w->descriptorCount=1;w->descriptorType=b->type;
  if(b->type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->set==3){fgo_vk_guest_uniform_storage u={0};uint32_t found=0;for(uint32_t k=0;k<count;++k){fgo_vk_guest_uniform_storage candidate={0};status=fgo_vk_guest_shaders_uniforms(shaders,request->program,stages[k].stage,&candidate);if(status)goto failed;if(candidate.set==b->set&&candidate.binding==b->binding){u=candidate;++found;}}
   if(found!=1||!u.native_descriptor_present||u.native_byte_count<b->minimum_bytes){status=FGO_UNAVAILABLE;goto failed;}status=uniform_copy(g,&u,&buffers[i]);if(status)goto failed;w->pBufferInfo=&buffers[i];
   evidence[i].stage=u.stage;evidence[i].bytes=u.native_byte_count;evidence[i].revision=u.revision;evidence[i].content=bytes_fingerprint(u.data,u.native_byte_count);
  }else if(b->type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&b->set==2){fgo_vk_guest_texture texture={0};VkSampler sampler=VK_NULL_HANDLE;
   if(b->binding<48)status=sampled(g,resources,b->binding,&texture,&sampler,&evidence[i]);
   else if(b->binding==96&&receipt.texture64_preflight_count==1){const fgo_vk_guest_texture64_preflight *p=&receipt.texture64_preflight[0];fgo_vk_guest_uniform_storage u={0};uint32_t found=0;for(uint32_t k=0;k<count;++k){fgo_vk_guest_uniform_storage candidate={0};status=fgo_vk_guest_shaders_uniforms(shaders,request->program,stages[k].stage,&candidate);if(status)goto failed;if(candidate.set==p->uniform_set&&candidate.binding==p->uniform_binding){u=candidate;++found;}}
    if(found!=1||!u.initialized||p->token_bytes!=8||p->uniform_offset>u.byte_count||8>u.byte_count-p->uniform_offset){status=FGO_UNAVAILABLE;goto failed;}
    uint64_t token=0;memcpy(&token,u.data+p->uniform_offset,8);uint32_t slot=0;status=fgo_vk_guest_resources_handle(resources,token,&texture,&sampler,&slot);
    /* Tuple retains backing view/sampler. Owner executes no guest mutations
       until fence completion; descriptor snapshots keep full-token identity. */
    if(!status&&(texture.target!=0xde1||texture.layers!=1||!texture.image||!texture.view||!sampler))status=FGO_UNAVAILABLE;
   }else status=FGO_UNAVAILABLE;
   if(status)goto failed;
   uint32_t image_proofs=0;for(uint32_t j=0;j<receipt.sampled_image_count;++j){const fgo_vk_guest_sampled_image *proof=&receipt.sampled_images[j];if(proof->set==b->set&&proof->binding==b->binding&&proof->dimension==1&&!proof->arrayed&&!proof->multisampled&&!proof->depth&&proof->scalar_kind==FGO_VK_GUEST_SAMPLED_FLOAT&&proof->scalar_bytes==4)++image_proofs;}
   /* Current depth-copy proof deliberately accepts only its actual depth
      sampled view. Other format classes require their own proven binder. */
   if(image_proofs!=1||texture.image==target.depth_image||texture.aspect!=VK_IMAGE_ASPECT_DEPTH_BIT||(texture.format!=VK_FORMAT_D32_SFLOAT&&texture.format!=VK_FORMAT_D32_SFLOAT_S8_UINT)){status=FGO_UNAVAILABLE;goto failed;}
   uint32_t comparison=0,linear=0;status=fgo_vk_guest_resources_sampler_state(resources,sampler,&comparison,&linear);if(status)goto failed;if(comparison){status=FGO_UNAVAILABLE;goto failed;}
   VkFormatProperties properties={0};g->env.get_format_properties(g->env.physical,texture.format,&properties);if(!(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)||(linear&&!(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))){status=FGO_UNAVAILABLE;goto failed;}
   images[i]=(VkDescriptorImageInfo){sampler,texture.view,texture.layout};w->pImageInfo=&images[i];
   evidence[i].format=texture.format;evidence[i].aspect=texture.aspect;evidence[i].width=texture.width;evidence[i].height=texture.height;
  }else{status=FGO_UNAVAILABLE;goto failed;}
 }
 g->UpdateDescriptorSets(g->env.device,receipt.binding_count,writes,0,NULL);
 status=native(g,g->ResetCommandPool(g->env.device,g->pool,0),"reset command pool");if(status)goto failed;VkCommandBufferBeginInfo begin={0};begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;status=native(g,g->BeginCommandBuffer(g->command,&begin),"begin");if(status)goto failed;
 VkRenderPassBeginInfo pass={0};pass.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;pass.renderPass=target.render_pass;pass.framebuffer=target.framebuffer;pass.renderArea=(VkRect2D){{0,0},{target.width,target.height}};g->CmdBeginRenderPass(g->command,&pass,VK_SUBPASS_CONTENTS_INLINE);
 g->CmdBindPipeline(g->command,VK_PIPELINE_BIND_POINT_GRAPHICS,receipt.pipeline);g->CmdBindDescriptorSets(g->command,VK_PIPELINE_BIND_POINT_GRAPHICS,receipt.layout,0,4,sets,0,NULL);
 /* Offscreen storage preserves guest GL row zero as native image row zero,
    as uploads, sampling and transfer copies already do. Positive height maps
    guest clip Y=-1 to that row. Presentation needs its own explicit origin
    conversion; this narrow depth-copy path does not present or enable cull. */
 VkViewport viewport={(float)vx,(float)vy,(float)vw,(float)vh,0,1};VkRect2D scissor={{0,0},{target.width,target.height}};g->CmdSetViewport(g->command,0,1,&viewport);g->CmdSetScissor(g->command,0,1,&scissor);
 g->CmdDraw(g->command,request->count,request->instances,request->first,0);g->CmdEndRenderPass(g->command);
 status=native(g,g->EndCommandBuffer(g->command),"end");if(status)goto failed;status=native(g,g->ResetFences(g->env.device,1,&g->fence),"reset fence");if(status)goto failed;
 VkSubmitInfo submit={0};submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;submit.commandBufferCount=1;submit.pCommandBuffers=&g->command;status=native(g,g->QueueSubmit(g->env.queue,1,&submit,g->fence),"submit");if(status){g->failed=1;goto failed;}g->pending=1;++g->stats.submitted;
 status=native(g,g->WaitForFences(g->env.device,1,&g->fence,VK_TRUE,UINT64_C(5000000000)),"completion");if(status){g->failed=1;goto failed;}g->pending=0;++g->stats.completed;
 /* Only proven completed submissions produce a draw row. Caller RVAs and
    original shader IDs join this owner-serialized ledger with gfx_trace.tsv. */
 fprintf(g->trace,"%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%d\t%d\t%d\t1\t1\t%016llx\t%u\t0\t0\n",request->program,request->target,request->mode,request->first,request->count,request->instances,target.width,target.height,receipt.binding_count,vx,vy,vw,vh,(unsigned long long)receipt.cache_key,target.depth_format);
 for(uint32_t i=0;i<count;++i)fprintf(g->trace,"# shader\t%u\t%u\t%s\n",request->program,stages[i].stage,paths[i]);
 for(uint32_t i=0;i<receipt.binding_count;++i){const fgo_vk_guest_pipeline_binding *b=&receipt.bindings[i];const binding_evidence *e=&evidence[i];
  fprintf(g->trace,"# binding\t%u\t%u\t%u\t%u\t%u\t%llu\t%llu\t%016llx\t%u\t%u\t%u\t%u\t%u\t%u\n",request->program,b->set,b->binding,b->type,e->stage,(unsigned long long)e->bytes,(unsigned long long)e->revision,(unsigned long long)e->content,e->texture,e->sampler,e->format,e->aspect,e->width,e->height);
 }
 fflush(g->trace);release_data(g);return FGO_OK;
failed:++g->stats.failed;if(!g->failed&&!g->pending)release_data(g);return status;
}
fgo_status fgo_vk_guest_draws_stats(fgo_vk_guest_draws *g,fgo_vk_guest_draw_stats *out){if(!g||!out)return FGO_INVALID;*out=g->stats;return FGO_OK;}
fgo_status fgo_vk_guest_draws_close_report(fgo_vk_guest_draws *g,fgo_vk_guest_draw_stats *out){
 if(!g||!g->env.owner_thread(g->env.user))return FGO_INVALID;fgo_status status=native(g,g->QueueWaitIdle(g->env.queue),"close completion");if(status){if(out)*out=g->stats;return status;}
 /* A successful queue wait proves the retained submission completed even if
    its earlier fence wait timed out. pending is cleared exactly once. */
 if(g->pending){++g->stats.completed;g->pending=0;}
 release_data(g);g->DestroyFence(g->env.device,g->fence,NULL);g->DestroyCommandPool(g->env.device,g->pool,NULL);if(out)*out=g->stats;if(fclose(g->trace))fgo_log(g->env.diagnostics,2,"Vulkan draw diagnostic close failed");free(g);return FGO_OK;
}
