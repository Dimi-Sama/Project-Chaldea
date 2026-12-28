/* Owned callback-contract fixture, not native GPU validation. Exercises
   rollback, cached ownership and metadata rejection before root's GPU run. */
#include "guest_vk_pipeline.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"pipeline contract failure line %d\n",__LINE__);return 1;}}while(0)
static uint32_t sets_created,sets_destroyed,layouts_created,layouts_destroyed,pipelines_created,pipelines_destroyed,caches_destroyed;
static uint32_t fail_set,fail_pipeline,fail_wait,expected_stages=2,expected_attributes,vertex_format_supported=1,expected_compute,expected_texture64,expected_depth_draw,expected_token_count=1,expected_shared_host;
static uint32_t expected_explicit_formats,expected_vertex_bindings;
static uint32_t expected_indexed_color;
static uint32_t expected_original_ubo_token;
static VkFormat denied_vertex_format;
static VkVertexInputAttributeDescription expected_vertex_formats[3];
void fgo_log(fgo_diagnostics log,uint32_t severity,const char *message){(void)log;(void)severity;(void)message;}
static int owner(void *user){(void)user;return 1;}
static VKAPI_ATTR VkResult VKAPI_CALL create_cache(VkDevice d,const VkPipelineCacheCreateInfo *i,const VkAllocationCallbacks *a,VkPipelineCache *out){(void)d;(void)i;(void)a;*out=(VkPipelineCache)(uintptr_t)1;return VK_SUCCESS;}
static VKAPI_ATTR void VKAPI_CALL destroy_cache(VkDevice d,VkPipelineCache p,const VkAllocationCallbacks *a){(void)d;(void)p;(void)a;++caches_destroyed;}
static VKAPI_ATTR VkResult VKAPI_CALL create_set(VkDevice d,const VkDescriptorSetLayoutCreateInfo *i,const VkAllocationCallbacks *a,VkDescriptorSetLayout *out){
    (void)d;(void)a;++sets_created;if(fail_set==sets_created){*out=VK_NULL_HANDLE;return VK_ERROR_OUT_OF_HOST_MEMORY;}
    if(i->bindingCount){if(i->bindingCount!=1)return VK_ERROR_INITIALIZATION_FAILED;const VkDescriptorSetLayoutBinding *b=i->pBindings;
        if(expected_original_ubo_token){if(b->descriptorCount!=1||b->stageFlags!=VK_SHADER_STAGE_VERTEX_BIT||!((b->binding==1&&b->descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)||(b->binding==97&&b->descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)))return VK_ERROR_INITIALIZATION_FAILED;}
        else if(expected_indexed_color){if(b->descriptorCount!=1||!((b->binding==0&&b->descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->stageFlags==VK_SHADER_STAGE_VERTEX_BIT)||(b->binding==1&&b->descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->stageFlags==VK_SHADER_STAGE_FRAGMENT_BIT)||(b->binding==96&&b->descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&b->stageFlags==VK_SHADER_STAGE_FRAGMENT_BIT)))return VK_ERROR_INITIALIZATION_FAILED;}
        else if(expected_compute){if(b->stageFlags!=VK_SHADER_STAGE_COMPUTE_BIT||!((b->binding==0&&b->descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)||(b->binding==2&&b->descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)))return VK_ERROR_INITIALIZATION_FAILED;}
        else if(expected_texture64){if(b->stageFlags!=(expected_shared_host?(VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT):VK_SHADER_STAGE_FRAGMENT_BIT)||!((b->binding==96&&b->descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&b->descriptorCount==expected_token_count)||(b->binding==1&&b->descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)))return VK_ERROR_INITIALIZATION_FAILED;}
        else if(expected_depth_draw){if(b->stageFlags!=VK_SHADER_STAGE_FRAGMENT_BIT||b->binding||b->descriptorType!=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)return VK_ERROR_INITIALIZATION_FAILED;}
        else if(b->binding!=1||b->descriptorType!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||b->stageFlags!=VK_SHADER_STAGE_FRAGMENT_BIT)return VK_ERROR_INITIALIZATION_FAILED;}
    *out=(VkDescriptorSetLayout)(uintptr_t)(10+sets_created);return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL destroy_set(VkDevice d,VkDescriptorSetLayout p,const VkAllocationCallbacks *a){(void)d;(void)p;(void)a;++sets_destroyed;}
static VKAPI_ATTR VkResult VKAPI_CALL create_layout(VkDevice d,const VkPipelineLayoutCreateInfo *i,const VkAllocationCallbacks *a,VkPipelineLayout *out){(void)d;(void)a;++layouts_created;if(i->setLayoutCount!=4)return VK_ERROR_INITIALIZATION_FAILED;*out=(VkPipelineLayout)(uintptr_t)(100+layouts_created);return VK_SUCCESS;}
static VKAPI_ATTR void VKAPI_CALL destroy_layout(VkDevice d,VkPipelineLayout p,const VkAllocationCallbacks *a){(void)d;(void)p;(void)a;++layouts_destroyed;}
static VKAPI_ATTR VkResult VKAPI_CALL create_pipeline(VkDevice d,VkPipelineCache cache,uint32_t count,const VkGraphicsPipelineCreateInfo *i,const VkAllocationCallbacks *a,VkPipeline *out){
    (void)d;(void)cache;(void)a;++pipelines_created;if(fail_pipeline){*out=VK_NULL_HANDLE;return VK_ERROR_OUT_OF_HOST_MEMORY;}
    if(count!=1||i->stageCount!=expected_stages||i->pVertexInputState->vertexAttributeDescriptionCount!=expected_attributes||i->pInputAssemblyState->primitiveRestartEnable||i->pInputAssemblyState->topology!=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST||i->pDepthStencilState->depthCompareOp!=((expected_depth_draw||expected_indexed_color)?VK_COMPARE_OP_ALWAYS:VK_COMPARE_OP_LESS_OR_EQUAL)||i->pRasterizationState->cullMode!=((expected_depth_draw||expected_indexed_color)?VK_CULL_MODE_NONE:VK_CULL_MODE_BACK_BIT)||i->pDynamicState->dynamicStateCount!=2)return VK_ERROR_INITIALIZATION_FAILED;
    if(expected_indexed_color){const VkPipelineColorBlendStateCreateInfo *cb=i->pColorBlendState;const VkPipelineColorBlendAttachmentState *b=cb->pAttachments;
        if(i->pDepthStencilState->depthTestEnable||i->pDepthStencilState->depthWriteEnable||i->pRasterizationState->rasterizerDiscardEnable||cb->attachmentCount!=1||!b||!b->blendEnable||b->colorWriteMask!=15||b->srcColorBlendFactor!=VK_BLEND_FACTOR_SRC_ALPHA||b->dstColorBlendFactor!=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA||b->srcAlphaBlendFactor!=VK_BLEND_FACTOR_SRC_ALPHA||b->dstAlphaBlendFactor!=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA||b->colorBlendOp!=VK_BLEND_OP_ADD||b->alphaBlendOp!=VK_BLEND_OP_ADD)return VK_ERROR_INITIALIZATION_FAILED;}
    if(expected_depth_draw&&(i->pColorBlendState->attachmentCount||i->pColorBlendState->pAttachments||i->pRasterizationState->rasterizerDiscardEnable||!i->pDepthStencilState->depthWriteEnable||!i->pDepthStencilState->depthTestEnable))return VK_ERROR_INITIALIZATION_FAILED;
    if(expected_attributes){const VkPipelineVertexInputStateCreateInfo *v=i->pVertexInputState;
        if(v->vertexBindingDescriptionCount!=(expected_explicit_formats?expected_vertex_bindings:1u))return VK_ERROR_INITIALIZATION_FAILED;
        for(uint32_t k=0;k<v->vertexBindingDescriptionCount;++k)if(v->pVertexBindingDescriptions[k].stride!=(expected_indexed_color?24u:0u)||v->pVertexBindingDescriptions[k].inputRate!=VK_VERTEX_INPUT_RATE_VERTEX)return VK_ERROR_INITIALIZATION_FAILED;
        if(!expected_explicit_formats&&v->pVertexBindingDescriptions[0].binding)return VK_ERROR_INITIALIZATION_FAILED;
        for(uint32_t k=0;k<expected_attributes;++k){const VkVertexInputAttributeDescription *got=&v->pVertexAttributeDescriptions[k];
            VkVertexInputAttributeDescription initial={k,0,VK_FORMAT_R32G32B32A32_SFLOAT,0};const VkVertexInputAttributeDescription *want=expected_explicit_formats?&expected_vertex_formats[k]:&initial;
            if(got->location!=want->location||got->binding!=want->binding||got->format!=want->format||got->offset!=want->offset)return VK_ERROR_INITIALIZATION_FAILED;
            uint32_t found=0;for(uint32_t b=0;b<v->vertexBindingDescriptionCount;++b)if(v->pVertexBindingDescriptions[b].binding==got->binding)++found;if(found!=1)return VK_ERROR_INITIALIZATION_FAILED;
        }
    }
    if(expected_stages==1&&(i->pStages[0].stage!=VK_SHADER_STAGE_VERTEX_BIT||i->pRasterizationState->rasterizerDiscardEnable||!i->pDepthStencilState->depthTestEnable||!i->pDepthStencilState->depthWriteEnable||i->pColorBlendState->pAttachments[0].colorWriteMask!=15))return VK_ERROR_INITIALIZATION_FAILED;
    *out=(VkPipeline)(uintptr_t)(200+pipelines_created);return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL destroy_pipeline(VkDevice d,VkPipeline p,const VkAllocationCallbacks *a){(void)d;(void)p;(void)a;++pipelines_destroyed;}
static VKAPI_ATTR VkResult VKAPI_CALL create_compute(VkDevice d,VkPipelineCache cache,uint32_t count,const VkComputePipelineCreateInfo *i,const VkAllocationCallbacks *a,VkPipeline *out){(void)d;(void)cache;(void)a;++pipelines_created;if(fail_pipeline){*out=VK_NULL_HANDLE;return VK_ERROR_OUT_OF_HOST_MEMORY;}if(!expected_compute||count!=1||i->stage.stage!=VK_SHADER_STAGE_COMPUTE_BIT||!i->stage.module||strcmp(i->stage.pName,"main")||!i->layout||i->stage.pSpecializationInfo)return VK_ERROR_INITIALIZATION_FAILED;*out=(VkPipeline)(uintptr_t)(200+pipelines_created);return VK_SUCCESS;}
static VKAPI_ATTR VkResult VKAPI_CALL wait_queue(VkQueue q){(void)q;return fail_wait?VK_ERROR_DEVICE_LOST:VK_SUCCESS;}
static VKAPI_ATTR void VKAPI_CALL format_properties(VkPhysicalDevice physical,VkFormat format,VkFormatProperties *out){(void)physical;memset(out,0,sizeof *out);if(vertex_format_supported&&format!=denied_vertex_format&&(format==VK_FORMAT_R32G32B32A32_SFLOAT||(expected_explicit_formats&&(format==VK_FORMAT_R32_SFLOAT||format==VK_FORMAT_R32G32_SFLOAT||format==VK_FORMAT_R32G32B32_SFLOAT||format==VK_FORMAT_R8G8B8A8_USCALED))))out->bufferFeatures=VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT;}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL get_proc(VkDevice d,const char *name){(void)d;
#define PROC(n,f) if(!strcmp(name,n))return (PFN_vkVoidFunction)f
    PROC("vkCreatePipelineCache",create_cache);PROC("vkDestroyPipelineCache",destroy_cache);PROC("vkCreateDescriptorSetLayout",create_set);PROC("vkDestroyDescriptorSetLayout",destroy_set);PROC("vkCreatePipelineLayout",create_layout);PROC("vkDestroyPipelineLayout",destroy_layout);PROC("vkCreateGraphicsPipelines",create_pipeline);PROC("vkCreateComputePipelines",create_compute);PROC("vkDestroyPipeline",destroy_pipeline);PROC("vkQueueWaitIdle",wait_queue);
#undef PROC
    return NULL;
}
static int text(const char *path,const char *value){FILE *f=fopen(path,"wb");if(!f)return 0;size_t n=strlen(value),done=fwrite(value,1,n,f);int closed=fclose(f);return done==n&&!closed;}
int main(int argc,char **argv){
    CHECK(argc==3);const char *paths[]={argv[1],argv[2]};
    const char *vertex="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\n";
    const char *fragment="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t16\nDESCRIPTOR\t3\t1\t6\t1\t16\towned\nIO\t3\t0\t1\tfloat\t4\t4\t0\t0\towned_result\n";
    CHECK(text(paths[0],vertex)&&text(paths[1],fragment));
    fgo_vk_guest_environment e={0};e.version=1;e.device=(VkDevice)(uintptr_t)1;e.queue=(VkQueue)(uintptr_t)1;e.default_render_pass=(VkRenderPass)(uintptr_t)1;e.get_device_proc=get_proc;e.owner_thread=owner;e.get_format_properties=format_properties;
    VkPhysicalDeviceLimits *l=&e.properties.limits;l->maxBoundDescriptorSets=4;l->maxPerStageDescriptorUniformBuffers=l->maxPerStageDescriptorStorageBuffers=l->maxPerStageDescriptorSamplers=l->maxPerStageDescriptorSampledImages=l->maxPerStageDescriptorStorageImages=128;
    l->maxDescriptorSetUniformBuffers=l->maxDescriptorSetStorageBuffers=l->maxDescriptorSetSamplers=l->maxDescriptorSetSampledImages=l->maxDescriptorSetStorageImages=128;l->maxFragmentOutputAttachments=8;l->maxFragmentCombinedOutputResources=128;l->maxUniformBufferRange=l->maxStorageBufferRange=65536;l->lineWidthRange[0]=l->lineWidthRange[1]=1;
    l->maxVertexInputAttributes=32;l->maxVertexInputBindings=16;l->maxVertexInputAttributeOffset=2047;
    l->maxComputeWorkGroupSize[0]=l->maxComputeWorkGroupSize[1]=l->maxComputeWorkGroupSize[2]=1024;l->maxComputeWorkGroupInvocations=1024;l->maxPerStageResources=128;
    fgo_vk_guest_pipeline_state s={0};s.version=1;s.capabilities=1|(1u<<2)|(1u<<8);s.topology=4;s.depth_write=1;s.depth_function=0x203;s.cull_face=0x405;s.front_face=0x901;s.polygon_mode=0x1b02;s.blend_source_rgb=s.blend_source_alpha=1;s.blend_equation=0x8006;s.stencil_function=0x207;s.stencil_mask=UINT32_MAX;s.stencil_fail=s.stencil_depth_fail=s.stencil_pass=0x1e00;s.color_mask=15;s.line_width=1;s.clip_origin=0x8ca1;s.clip_depth=0x935e;s.validation_only=1;
    VkPipelineShaderStageCreateInfo stages[2]={{0},{0}};for(uint32_t i=0;i<2;++i){stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;stages[i].pName="main";stages[i].module=(VkShaderModule)(uintptr_t)(i+1);}stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;
    fgo_vk_guest_pipelines *g=NULL;CHECK(!fgo_vk_guest_pipelines_open(&e,&g));fgo_vk_guest_pipeline_receipt receipt={0};
#define VALIDATE(p) fgo_vk_guest_pipelines_validate(g,p,stages,2,paths,&s,e.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)
    CHECK(!VALIDATE(1));CHECK(receipt.pipeline&&receipt.layout&&receipt.validation_only&&!receipt.draw_ready);CHECK(receipt.binding_count==1&&receipt.bindings[0].minimum_bytes==16);CHECK(sets_created==4&&layouts_created==1&&pipelines_created==1);
    VkPipeline first=receipt.pipeline;CHECK(!VALIDATE(1)&&receipt.pipeline==first);CHECK(sets_created==4&&pipelines_created==1);
    fail_pipeline=1;CHECK(VALIDATE(2)==FGO_DRIVER_ERROR);CHECK(!receipt.pipeline);CHECK(sets_destroyed==4&&layouts_destroyed==1&&pipelines_destroyed==0);fail_pipeline=0;
    fail_set=sets_created+2;CHECK(VALIDATE(3)==FGO_DRIVER_ERROR);CHECK(sets_destroyed==5);fail_set=0;
    uint32_t before=sets_created;
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t1\t0\t1\tfloat\t4\t3\t0\t0\towned_input\n"));CHECK(VALIDATE(4)==FGO_UNAVAILABLE&&sets_created==before);
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t3\t0\t1\tfloat\t4\t2\t0\t0\towned_output\n"));
    CHECK(text(paths[1],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t0\nIO\t1\t0\t1\tfloat\t4\t3\t0\t0\towned_input\n"));CHECK(VALIDATE(5)==FGO_UNAVAILABLE&&sets_created==before);
    CHECK(text(paths[0],vertex)&&text(paths[1],fragment));CHECK(!fgo_vk_guest_pipelines_forget(g,1));CHECK(pipelines_destroyed==1&&layouts_destroyed==2&&sets_destroyed==9);
    CHECK(text(paths[1],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t0\nIO\t3\t0\t1\tfloat\t4\t1\t0\t0\towned_scalar\nIO\t3\t1\t1\tfloat\t4\t4\t0\t0\towned_second_output\n"));CHECK(!VALIDATE(6));CHECK(receipt.validation_only&&!receipt.draw_ready);CHECK(!fgo_vk_guest_pipelines_forget(g,6));
#define VERTEX_ONLY(p) fgo_vk_guest_pipelines_validate(g,p,stages,1,paths,&s,e.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)
    expected_stages=1;before=pipelines_created;CHECK(!VERTEX_ONLY(7)&&pipelines_created==before+1&&receipt.binding_count==0&&receipt.validation_only&&!receipt.draw_ready);
    first=receipt.pipeline;CHECK(!VERTEX_ONLY(7)&&receipt.pipeline==first&&pipelines_created==before+1);
    s.capabilities|=1u<<7;CHECK(VERTEX_ONLY(8)==FGO_UNAVAILABLE&&pipelines_created==before+1);s.capabilities&=~(1u<<7);
    uint32_t destroyed_before=sets_destroyed;fail_pipeline=1;CHECK(VERTEX_ONLY(9)==FGO_DRIVER_ERROR&&!receipt.pipeline&&sets_destroyed==destroyed_before+4);fail_pipeline=0;
    stages[0].stage=VK_SHADER_STAGE_FRAGMENT_BIT;CHECK(VERTEX_ONLY(10)==FGO_UNAVAILABLE);stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;
    CHECK(!fgo_vk_guest_pipelines_forget(g,7));
    expected_stages=2;expected_attributes=2;s.validation_default_vertex_formats=1;
    const char *float_vertex="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t1\t0\t1\tfloat\t4\t4\t0\t0\towned_position\nIO\t1\t1\t1\tfloat\t4\t2\t0\t0\towned_colour\n";
    CHECK(text(paths[0],float_vertex));before=pipelines_created;CHECK(!VALIDATE(11)&&pipelines_created==before+1&&receipt.validation_only&&!receipt.draw_ready);first=receipt.pipeline;CHECK(!VALIDATE(11)&&receipt.pipeline==first&&pipelines_created==before+1);
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t1\t0\t1\tint\t4\t4\t0\t0\towned_integer\n"));CHECK(VALIDATE(12)==FGO_UNAVAILABLE&&pipelines_created==before+1);CHECK(text(paths[0],float_vertex));
    vertex_format_supported=0;CHECK(VALIDATE(13)==FGO_UNAVAILABLE&&pipelines_created==before+1);vertex_format_supported=1;
    s.validation_default_vertex_formats=0;CHECK(VALIDATE(14)==FGO_UNAVAILABLE&&pipelines_created==before+1);s.validation_default_vertex_formats=1;
    fail_pipeline=1;destroyed_before=sets_destroyed;CHECK(VALIDATE(15)==FGO_DRIVER_ERROR&&sets_destroyed==destroyed_before+4&&!receipt.pipeline);fail_pipeline=0;CHECK(!fgo_vk_guest_pipelines_forget(g,11));
    expected_compute=1;stages[0].stage=VK_SHADER_STAGE_COMPUTE_BIT;
    const char *compute="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t32\t8\t3\nBLOCK\t3\t2\t32\nDESCRIPTOR\t1\t0\t7\t1\t0\towned_storage\nSTORAGE_RUNTIME\t1\t0\t0\t8\t8\tvalues\nDESCRIPTOR\t3\t2\t6\t1\t32\towned_constants\nRESOURCE_MAPPING\tSSBO\t0\t1\t0\t1\tOwnedStorage\n";CHECK(text(paths[0],compute));
#define COMPUTE(p) fgo_vk_guest_pipelines_validate_compute(g,p,stages,paths[0],&receipt)
    before=pipelines_created;CHECK(!COMPUTE(16)&&pipelines_created==before+1&&receipt.bind_point==VK_PIPELINE_BIND_POINT_COMPUTE&&receipt.binding_count==2&&receipt.validation_only&&!receipt.draw_ready);first=receipt.pipeline;CHECK(!COMPUTE(16)&&receipt.pipeline==first&&pipelines_created==before+1);
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t1024\t2\t1\nBLOCK\t3\t2\t0\n"));CHECK(COMPUTE(17)==FGO_UNAVAILABLE&&pipelines_created==before+1);CHECK(text(paths[0],compute));
    fail_pipeline=1;destroyed_before=sets_destroyed;CHECK(COMPUTE(18)==FGO_DRIVER_ERROR&&sets_destroyed==destroyed_before+4&&!receipt.pipeline);fail_pipeline=0;
    stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;CHECK(COMPUTE(19)==FGO_UNAVAILABLE);stages[0].stage=VK_SHADER_STAGE_COMPUTE_BIT;CHECK(!fgo_vk_guest_pipelines_forget(g,16));
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t1\t1\t1\nBLOCK\t3\t2\t0\nDESCRIPTOR\t0\t0\t7\t1\t0\towned_storage\nRESOURCE_MAPPING\tSSBO\t0\t0\t0\t1\tOwnedStorage\n"));CHECK(COMPUTE(20)==FGO_INVALID);
    fail_wait=1;fgo_vk_guest_pipeline_stats retained={0};CHECK(fgo_vk_guest_pipelines_close_report(g,&retained)==FGO_DRIVER_ERROR&&caches_destroyed==0&&retained.caches_created==1&&retained.caches_released==0);fgo_vk_guest_pipeline_stats stats={0};CHECK(!fgo_vk_guest_pipelines_stats(g,&stats)&&stats.created==5&&stats.cache_hits==4&&stats.failed==5&&stats.live==0);CHECK(stats.graphics_created==4&&stats.compute_created==1);fail_wait=0;CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&caches_destroyed==1);
    CHECK(stats.created==stats.destroyed&&stats.live==0&&stats.graphics_created+stats.compute_created==stats.created);
    CHECK(stats.native_pipeline_handles_created==stats.native_pipeline_handles_released&&stats.native_pipeline_handles_created==5);
    CHECK(stats.descriptor_layouts_created==stats.descriptor_layouts_released&&stats.pipeline_layouts_created==stats.pipeline_layouts_released&&stats.caches_created==stats.caches_released&&stats.caches_created==1);
    /* Exact observed VAO0 formats: native declaration checks below inspect
       every format/offset/binding and independent state changes must miss the
       cache. This callback fixture supplies no vertex data and performs no draw. */
    expected_compute=0;expected_stages=2;expected_attributes=3;expected_explicit_formats=1;expected_vertex_bindings=3;stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;
    fgo_vk_guest_pipeline_state saved_state=s;s.validation_default_vertex_formats=0;s.validation_vertex_format_count=FGO_VK_GUEST_VERTEX_FORMAT_LIMIT;
    for(uint32_t k=0;k<FGO_VK_GUEST_VERTEX_FORMAT_LIMIT;++k)s.vertex_formats[k]=(fgo_vk_guest_vertex_format){4,0x1406,0,0,k};
    s.vertex_formats[0].size=3;s.vertex_formats[1]=(fgo_vk_guest_vertex_format){4,0x1401,0,12,1};s.vertex_formats[2]=(fgo_vk_guest_vertex_format){2,0x1406,0,16,2};
    expected_vertex_formats[0]=(VkVertexInputAttributeDescription){0,0,VK_FORMAT_R32G32B32_SFLOAT,0};
    expected_vertex_formats[1]=(VkVertexInputAttributeDescription){1,1,VK_FORMAT_R8G8B8A8_USCALED,12};
    expected_vertex_formats[2]=(VkVertexInputAttributeDescription){2,2,VK_FORMAT_R32G32_SFLOAT,16};
    const char *explicit_vertex="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t1\t0\t1\tfloat\t4\t3\t0\t0\towned_position\nIO\t1\t1\t1\tfloat\t4\t4\t0\t0\towned_color\nIO\t1\t2\t1\tfloat\t4\t2\t0\t0\towned_texcoord\n";
    CHECK(text(paths[0],explicit_vertex)&&text(paths[1],fragment)&&!fgo_vk_guest_pipelines_open(&e,&g));
    before=pipelines_created;CHECK(!VALIDATE(101)&&receipt.validation_only&&!receipt.draw_ready&&pipelines_created==before+1);first=receipt.pipeline;uint64_t format_key=receipt.cache_key;
    CHECK(!VALIDATE(101)&&receipt.pipeline==first&&pipelines_created==before+1);
    s.vertex_formats[1].relative_offset=13;expected_vertex_formats[1].offset=13;CHECK(!VALIDATE(101)&&receipt.pipeline!=first&&receipt.cache_key!=format_key&&pipelines_created==before+2);format_key=receipt.cache_key;
    s.vertex_formats[2].binding=5;expected_vertex_formats[2].binding=5;CHECK(!VALIDATE(101)&&receipt.cache_key!=format_key&&pipelines_created==before+3);format_key=receipt.cache_key;
    s.vertex_formats[15].size=3;CHECK(!VALIDATE(101)&&receipt.cache_key!=format_key&&pipelines_created==before+4);
    s.vertex_formats[0].size=1;expected_vertex_formats[0].format=VK_FORMAT_R32_SFLOAT;CHECK(!VALIDATE(101)&&pipelines_created==before+5);
    s.vertex_formats[0].size=4;expected_vertex_formats[0].format=VK_FORMAT_R32G32B32A32_SFLOAT;CHECK(!VALIDATE(101)&&pipelines_created==before+6);
    uint32_t formats_native_before=sets_created;
    s.validation_vertex_format_count=15;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.validation_vertex_format_count=16;
    s.validation_default_vertex_formats=1;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.validation_default_vertex_formats=0;
    s.vertex_formats[1].normalized=1;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.vertex_formats[1].normalized=0;
    s.vertex_formats[0].size=5;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.vertex_formats[0].size=4;
    s.vertex_formats[1].size=3;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.vertex_formats[1].size=4;
    s.vertex_formats[1].type=0x1404;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.vertex_formats[1].type=0x1401;
    s.vertex_formats[2].binding=16;CHECK(VALIDATE(101)==FGO_UNAVAILABLE);s.vertex_formats[2].binding=5;
    s.vertex_formats[2].relative_offset=2048;CHECK(VALIDATE(102)==FGO_UNAVAILABLE);s.vertex_formats[2].relative_offset=16;
    /* Native environment is captured at open: the separate service below
       verifies binding5 against an actual limit of5. */
    denied_vertex_format=VK_FORMAT_R8G8B8A8_USCALED;CHECK(VALIDATE(102)==FGO_UNAVAILABLE);denied_vertex_format=VK_FORMAT_UNDEFINED;
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t1\t17\t1\tfloat\t4\t4\t0\t0\toutside_records\n"));CHECK(VALIDATE(102)==FGO_UNAVAILABLE);CHECK(text(paths[0],explicit_vertex));
    CHECK(sets_created==formats_native_before&&pipelines_created==before+6);
    fail_pipeline=1;destroyed_before=sets_destroyed;CHECK(VALIDATE(102)==FGO_DRIVER_ERROR&&!receipt.pipeline&&sets_destroyed==destroyed_before+4);fail_pipeline=0;
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==6&&stats.cache_hits==1&&stats.failed==1&&stats.destroyed==6&&!stats.live&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released&&stats.descriptor_layouts_created==stats.descriptor_layouts_released&&stats.pipeline_layouts_created==stats.pipeline_layouts_released);
    l->maxVertexInputBindings=5;CHECK(!fgo_vk_guest_pipelines_open(&e,&g));formats_native_before=sets_created;CHECK(VALIDATE(103)==FGO_UNAVAILABLE&&sets_created==formats_native_before);CHECK(!fgo_vk_guest_pipelines_close(g));l->maxVertexInputBindings=16;
    s=saved_state;expected_explicit_formats=0;expected_texture64=1;expected_attributes=0;
    CHECK(!fgo_vk_guest_pipelines_open(&e,&g)&&text(paths[0],vertex));
    const char *token_layout="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t16\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_token_sampler\nDESCRIPTOR\t3\t1\t6\t1\t16\towned_constants\nTEXTURE64_PREFLIGHT\t1\t0\t0\t0\t8\t16\t3\t1\t2\t96\t0\nIO\t3\t0\t1\tfloat\t4\t4\t0\t0\towned_result\n";
    CHECK(text(paths[1],token_layout)&&!VALIDATE(1));CHECK(receipt.validation_only&&!receipt.draw_ready&&receipt.texture64_preflight_count==1&&receipt.texture64_preflight[0].token_bytes==8&&receipt.texture64_preflight[0].binding==96);
    CHECK(text(paths[1],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t16\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_sampler\nDESCRIPTOR\t3\t1\t6\t1\t16\towned_constants\n"));CHECK(VALIDATE(2)==FGO_INVALID);
    CHECK(text(paths[1],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t8\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_sampler\nDESCRIPTOR\t3\t1\t6\t1\t8\towned_constants\nTEXTURE64_PREFLIGHT\t1\t0\t0\t0\t8\t16\t3\t1\t2\t96\t0\n"));CHECK(VALIDATE(3)==FGO_INVALID);
    expected_token_count=2;
    const char *token_two_prefix="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t32\nDESCRIPTOR\t2\t96\t1\t2\t0\towned_token_sampler\nDESCRIPTOR\t3\t1\t6\t1\t32\towned_constants\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\nTEXTURE64_PREFLIGHT\t1\t0\t0\t0\t8\t16\t3\t1\t2\t96\t0\n";
    char token_two_layout[1024];snprintf(token_two_layout,sizeof token_two_layout,"%sTEXTURE64_PREFLIGHT\t1\t0\t1\t16\t8\t16\t3\t1\t2\t96\t1\n",token_two_prefix);CHECK(text(paths[1],token_two_layout)&&!VALIDATE(4));CHECK(receipt.texture64_preflight_count==2&&receipt.texture64_preflight[1].array_element==1&&receipt.texture64_preflight[1].uniform_offset==16&&receipt.texture64_preflight[1].consumer_slot==1&&!receipt.draw_ready);
    CHECK(text(paths[1],token_two_prefix)&&VALIDATE(5)==FGO_INVALID);
    snprintf(token_two_layout,sizeof token_two_layout,"%sTEXTURE64_PREFLIGHT\t1\t0\t1\t12\t8\t16\t3\t1\t2\t96\t1\n",token_two_prefix);CHECK(text(paths[1],token_two_layout)&&VALIDATE(6)==FGO_INVALID);
    for(uint32_t n=3;n<=8;n+=5){char bounded_layout[2048];expected_token_count=n;int used=snprintf(bounded_layout,sizeof bounded_layout,"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t%u\nDESCRIPTOR\t2\t96\t1\t%u\t0\towned_token_sampler\nDESCRIPTOR\t3\t1\t6\t1\t%u\towned_constants\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\n",16*n,n,16*n);for(uint32_t k=0;k<n;++k)used+=snprintf(bounded_layout+used,sizeof bounded_layout-(size_t)used,"TEXTURE64_PREFLIGHT\t1\t0\t%u\t%u\t8\t16\t3\t1\t2\t96\t%u\n",k,16*k,k);CHECK(text(paths[1],bounded_layout)&&!VALIDATE(10+n)&&receipt.texture64_preflight_count==n&&receipt.texture64_preflight[n-1].uniform_offset==16*(n-1)&&!receipt.draw_ready);}
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==4&&stats.destroyed==4&&stats.live==0&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released);
    expected_texture64=0;expected_depth_draw=1;CHECK(!fgo_vk_guest_pipelines_open(&e,&g));
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nIO\t3\t0\t1\tfloat\t4\t2\t0\t0\towned_coordinate\n"));
    const char *depth_prefix="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t0\nDESCRIPTOR\t2\t0\t1\t1\t0\towned_depth_sampler\nIO\t1\t0\t1\tfloat\t4\t2\t0\t0\towned_coordinate\n";
    char depth_layout[1024];snprintf(depth_layout,sizeof depth_layout,"%sSAMPLED_IMAGE\t2\t0\t1\t0\t0\t0\tfloat\t4\n",depth_prefix);CHECK(text(paths[1],depth_layout));
    s.validation_only=0;s.capabilities=1|(1u<<8)|(1u<<11);s.depth_function=0x207;s.color_mask=0;s.clip_depth=0x935f;
    fgo_vk_guest_target target={0};target.render_pass=(VkRenderPass)(uintptr_t)2;target.framebuffer=(VkFramebuffer)(uintptr_t)3;target.width=1920;target.height=1080;target.layers=1;target.has_depth=1;target.depth_format=VK_FORMAT_D32_SFLOAT;target.depth_aspect=VK_IMAGE_ASPECT_DEPTH_BIT;
#define DRAW(p) fgo_vk_guest_pipelines_prepare_draw(g,p,stages,2,paths,&s,&target,&receipt)
    before=pipelines_created;CHECK(!DRAW(1)&&pipelines_created==before+1&&!receipt.validation_only&&receipt.draw_ready);first=receipt.pipeline;CHECK(!DRAW(1)&&receipt.pipeline==first&&pipelines_created==before+1);
    CHECK(receipt.sampled_image_count==1&&receipt.sampled_images[0].dimension==1&&receipt.sampled_images[0].scalar_kind==FGO_VK_GUEST_SAMPLED_FLOAT&&receipt.sampled_images[0].scalar_bytes==4);
    s.clip_depth=0x935e;CHECK(DRAW(2)==FGO_UNAVAILABLE&&!receipt.pipeline);s.clip_depth=0x935f;
    target.color_count=1;CHECK(DRAW(3)==FGO_UNAVAILABLE);target.color_count=0;
    s.capabilities|=1u<<2;CHECK(DRAW(4)==FGO_UNAVAILABLE);s.capabilities&=~(1u<<2);
    fail_pipeline=1;destroyed_before=sets_destroyed;CHECK(DRAW(5)==FGO_DRIVER_ERROR&&!receipt.pipeline&&sets_destroyed==destroyed_before+4);fail_pipeline=0;
    CHECK(text(paths[1],depth_prefix));CHECK(DRAW(6)==FGO_UNAVAILABLE);
    const char *bad_images[]={"SAMPLED_IMAGE\t2\t0\t2\t0\t0\t0\tfloat\t4\n","SAMPLED_IMAGE\t2\t0\t1\t0\t0\t1\tfloat\t4\n","SAMPLED_IMAGE\t2\t0\t1\t1\t0\t0\tfloat\t4\n","SAMPLED_IMAGE\t2\t0\t1\t0\t1\t0\tfloat\t4\n","SAMPLED_IMAGE\t2\t0\t1\t0\t0\t0\tint\t4\n","SAMPLED_IMAGE\t2\t0\t1\t0\t0\t0\tfloat\t2\n","SAMPLED_IMAGE\t2\t0\t3\t0\t0\t0\tfloat\t4\n"};
    for(uint32_t k=0;k<7;++k){snprintf(depth_layout,sizeof depth_layout,"%s%s",depth_prefix,bad_images[k]);CHECK(text(paths[1],depth_layout)&&DRAW(7+k)==FGO_UNAVAILABLE&&!receipt.pipeline);}
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==1&&stats.destroyed==1&&stats.failed==1&&stats.live==0&&stats.descriptor_layouts_created==stats.descriptor_layouts_released&&stats.pipeline_layouts_created==stats.pipeline_layouts_released);
    /* A written vec4 at location0 is discarded by the proven zero-color-slot
       subpass. Keep previous service/counter checks intact and reject every
       other output shape before any native pipeline creation. */
    CHECK(!fgo_vk_guest_pipelines_open(&e,&g));
    const char *depth_image="SAMPLED_IMAGE\t2\t0\t1\t0\t0\t0\tfloat\t4\n";
    const char *discarded_output="IO\t3\t0\t1\tfloat\t4\t4\t0\t0\towned_discarded\n";
    snprintf(depth_layout,sizeof depth_layout,"%s%s%s",depth_prefix,depth_image,discarded_output);
    before=pipelines_created;CHECK(text(paths[1],depth_layout)&&!DRAW(1)&&receipt.draw_ready&&pipelines_created==before+1);
    const char *bad_outputs[]={"IO\t3\t1\t1\tfloat\t4\t4\t0\t0\twrong_location\n","IO\t3\t0\t1\tint\t4\t4\t0\t0\twrong_type\n","IO\t3\t0\t1\tfloat\t4\t3\t0\t0\twrong_components\n","IO\t3\t0\t2\tfloat\t4\t4\t0\t0\twrong_span\n","IO\t3\t0\t1\tfloat\t8\t4\t0\t0\twrong_width\n"};
    for(uint32_t k=0;k<5;++k){snprintf(depth_layout,sizeof depth_layout,"%s%s%s",depth_prefix,depth_image,bad_outputs[k]);CHECK(text(paths[1],depth_layout)&&DRAW(2+k)==FGO_UNAVAILABLE&&!receipt.pipeline&&pipelines_created==before+1);}
    snprintf(depth_layout,sizeof depth_layout,"%s%s%s%s",depth_prefix,depth_image,discarded_output,discarded_output);CHECK(text(paths[1],depth_layout)&&DRAW(7)==FGO_UNAVAILABLE&&!receipt.pipeline);
    snprintf(depth_layout,sizeof depth_layout,"%s%s%s",depth_prefix,depth_image,discarded_output);CHECK(text(paths[1],depth_layout));
    target.color_count=1;CHECK(DRAW(8)==FGO_UNAVAILABLE);target.color_count=0;
    s.color_mask=1;CHECK(DRAW(9)==FGO_UNAVAILABLE);s.color_mask=0;
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==1&&stats.destroyed==1&&!stats.live&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released&&stats.descriptor_layouts_created==stats.descriptor_layouts_released&&stats.pipeline_layouts_created==stats.pipeline_layouts_released);
    expected_depth_draw=0;expected_texture64=1;expected_token_count=1;s.validation_only=1;s.depth_function=0x203;s.capabilities=1|(1u<<2)|(1u<<8);s.color_mask=15;CHECK(!fgo_vk_guest_pipelines_open(&e,&g));
    const char *host_prefix="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t0\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_font_sampler\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\n";
    const char *host_row="HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants\n";
    const char *host_preflight="TEXTURE64_PREFLIGHT\t2\t0\t0\t0\t8\t16\t4294967295\t4294967295\t2\t96\t0\n";
    char host_layout[1024];snprintf(host_layout,sizeof host_layout,"%s%s%s",host_prefix,host_row,host_preflight);CHECK(text(paths[1],host_layout)&&!VALIDATE(1)&&receipt.binding_count==1&&receipt.texture64_preflight_count==1&&!receipt.draw_ready);
    CHECK(receipt.texture64_preflight[0].storage_kind==FGO_VK_GUEST_TOKEN_HOST_GL&&receipt.texture64_preflight[0].host_storage_bytes==16&&receipt.texture64_preflight[0].uniform_set==UINT32_MAX);
    snprintf(host_layout,sizeof host_layout,"%s%s",host_prefix,host_preflight);CHECK(text(paths[1],host_layout)&&VALIDATE(2)==FGO_INVALID);
    snprintf(host_layout,sizeof host_layout,"%sDESCRIPTOR\t3\t1\t6\t1\t16\towned_fake_ubo\n%s%s",host_prefix,host_row,host_preflight);CHECK(text(paths[1],host_layout)&&VALIDATE(3)==FGO_INVALID);
    snprintf(host_layout,sizeof host_layout,"%sHOST_TOKEN_STORAGE\t1\t0\t1\t16\t8\tfloat\t4\t4\tg_constants\n%s",host_prefix,host_preflight);CHECK(text(paths[1],host_layout)&&VALIDATE(4)==FGO_INVALID);
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==1&&stats.destroyed==1&&stats.live==0&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released);
    expected_shared_host=1;CHECK(!fgo_vk_guest_pipelines_open(&e,&g));
    char shared_vertex[1024];snprintf(shared_vertex,sizeof shared_vertex,"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_vertex_sampler\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\n%s%s",host_row,host_preflight);
    snprintf(host_layout,sizeof host_layout,"%s%s%s",host_prefix,host_row,host_preflight);CHECK(text(paths[0],shared_vertex)&&text(paths[1],host_layout)&&!VALIDATE(1));
    CHECK(receipt.texture64_preflight_count==1&&receipt.texture64_preflight[0].compatible_stages==(VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT)&&!receipt.draw_ready);
    const char *bad_host_rows[]={"HOST_TOKEN_STORAGE\t1\t1\t1\t16\t16\tfloat\t4\t4\tg_constants\n","HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tint\t4\t4\tg_constants\n","HOST_TOKEN_STORAGE\t1\t0\t2\t16\t32\tfloat\t4\t4\tg_constants\n","HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tother_constants\n"};
    for(uint32_t k=0;k<4;++k){snprintf(host_layout,sizeof host_layout,"%s%s%s",host_prefix,bad_host_rows[k],host_preflight);CHECK(text(paths[1],host_layout)&&VALIDATE(2+k)!=FGO_OK&&!receipt.pipeline);}
    snprintf(host_layout,sizeof host_layout,"%s%sTEXTURE64_PREFLIGHT\t2\t0\t0\t16\t8\t16\t4294967295\t4294967295\t2\t96\t0\n",host_prefix,host_row);CHECK(text(paths[1],host_layout)&&VALIDATE(7)!=FGO_OK);
    snprintf(host_layout,sizeof host_layout,"%s%s%s%s",host_prefix,host_row,host_row,host_preflight);CHECK(text(paths[1],host_layout)&&VALIDATE(8)!=FGO_OK);
    snprintf(host_layout,sizeof host_layout,"%sDESCRIPTOR\t3\t1\t6\t1\t16\towned_native_ubo\n%s%s",host_prefix,host_row,host_preflight);CHECK(text(paths[1],host_layout)&&VALIDATE(9)!=FGO_OK);
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==1&&stats.destroyed==1&&stats.live==0&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released);
    /* Fixed shared allocations are reflected, not inferred from source text;
       the native compute limit applies before any descriptor allocation. */
    expected_compute=1;expected_stages=1;expected_attributes=0;stages[0].stage=VK_SHADER_STAGE_COMPUTE_BIT;
    e.properties.limits.maxComputeWorkGroupSize[1]=16;e.properties.limits.maxComputeSharedMemorySize=7692;
    const char *shared_layout="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t16\t16\t1\nBLOCK\t3\t2\t0\nWORKGROUP_MEMORY\t1\t7692\n";
    CHECK(text(paths[0],shared_layout)&&!fgo_vk_guest_pipelines_open(&e,&g));
    CHECK(COMPUTE(201)==FGO_OK&&receipt.pipeline&&receipt.validation_only&&!receipt.draw_ready);
    destroyed_before=sets_created;
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t16\t16\t1\nBLOCK\t3\t2\t0\nWORKGROUP_MEMORY\t1\t7693\n"));
    CHECK(COMPUTE(202)==FGO_UNAVAILABLE&&sets_created==destroyed_before&&!receipt.pipeline);
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t16\t16\t1\nBLOCK\t3\t2\t0\nWORKGROUP_MEMORY\t1\t4\nWORKGROUP_MEMORY\t1\t4\n"));
    CHECK(COMPUTE(203)==FGO_INVALID&&sets_created==destroyed_before&&!receipt.pipeline);
    CHECK(text(paths[0],"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tcomp\nLOCAL_SIZE\t16\t16\t1\nBLOCK\t3\t2\t0\nWORKGROUP_MEMORY\t2\t4\n"));
    CHECK(COMPUTE(204)==FGO_INVALID&&sets_created==destroyed_before&&!receipt.pipeline);
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==1&&stats.destroyed==1&&!stats.live&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released&&stats.caches_created==stats.caches_released);
    /* First UI contract uses real color-only pass semantics, packed input,
       native clip proof and native loose storage (the combiner remains live).
       This CPU fixture checks native create arguments, not pixel execution. */
    expected_compute=expected_depth_draw=expected_texture64=expected_shared_host=0;
    expected_indexed_color=1;expected_stages=2;expected_attributes=3;expected_explicit_formats=1;expected_vertex_bindings=1;
    stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;
    expected_vertex_formats[0]=(VkVertexInputAttributeDescription){0,0,VK_FORMAT_R32G32B32_SFLOAT,0};
    expected_vertex_formats[1]=(VkVertexInputAttributeDescription){1,0,VK_FORMAT_R8G8B8A8_USCALED,12};
    expected_vertex_formats[2]=(VkVertexInputAttributeDescription){2,0,VK_FORMAT_R32G32_SFLOAT,16};
    e.properties.limits.maxVertexInputBindingStride=2048;
    const char *ui_vertex_prefix="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tvert\nBLOCK\t3\t0\t0\n";
    const char *ui_clip="VERTEX_CLIP_DEPTH\t1\t37726\t37727\n";
    const char *ui_common="DESCRIPTOR\t0\t0\t6\t1\t64\towned_common\n";
    const char *ui_vertex_io="IO\t1\t0\t1\tfloat\t4\t3\t0\t0\towned_position\nIO\t1\t1\t1\tfloat\t4\t4\t0\t0\towned_color\nIO\t1\t2\t1\tfloat\t4\t2\t0\t0\towned_texcoord\nIO\t3\t0\t1\tfloat\t4\t4\t0\t0\towned_color\nIO\t3\t1\t1\tfloat\t4\t2\t0\t0\towned_texcoord\n";
    const char *ui_fragment="FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t16\nDESCRIPTOR\t3\t1\t6\t1\t16\towned_constants\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_sampler\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\nTEXTURE64_PREFLIGHT\t1\t0\t0\t0\t8\t16\t3\t1\t2\t96\t0\nIO\t1\t0\t1\tfloat\t4\t4\t0\t0\towned_color\nIO\t1\t1\t1\tfloat\t4\t2\t0\t0\towned_texcoord\nIO\t3\t0\t1\tfloat\t4\t4\t0\t0\towned_result\n";
    char ui_vertex_layout[2048];snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%s%s%s%s",ui_vertex_prefix,ui_clip,ui_common,ui_vertex_io);
    CHECK(text(paths[0],ui_vertex_layout)&&text(paths[1],ui_fragment)&&!fgo_vk_guest_pipelines_open(&e,&g));
    memset(&s,0,sizeof s);s.version=1;s.topology=4;s.indexed_draw=1;s.capabilities=1u<<1;s.depth_function=0x207;
    s.front_face=0x901;s.polygon_mode=0x1b02;s.color_mask=15;s.line_width=1;s.clip_origin=0x8ca1;s.clip_depth=0x935e;
    s.blend_source_rgb=s.blend_source_alpha=0x302;s.blend_target_rgb=s.blend_target_alpha=0x303;s.blend_equation=0x8006;
    s.stencil_function=0x207;s.stencil_fail=s.stencil_depth_fail=s.stencil_pass=0x1e00;s.validation_vertex_format_count=16;
    for(uint32_t k=0;k<16;++k)s.vertex_formats[k]=(fgo_vk_guest_vertex_format){4,0x1406,0,0,0};
    s.vertex_formats[0]=(fgo_vk_guest_vertex_format){3,0x1406,0,0,0};s.vertex_formats[1]=(fgo_vk_guest_vertex_format){4,0x1401,0,12,0};s.vertex_formats[2]=(fgo_vk_guest_vertex_format){2,0x1406,0,16,0};s.vertex_strides[0]=24;
    target=(fgo_vk_guest_target){0};target.render_pass=(VkRenderPass)(uintptr_t)4;target.framebuffer=(VkFramebuffer)(uintptr_t)5;target.width=640;target.height=480;target.layers=1;target.color_count=1;target.color_formats[0]=VK_FORMAT_R8G8B8A8_UNORM;
#define INDEXED(p) fgo_vk_guest_pipelines_prepare_indexed(g,p,stages,2,paths,&s,&target,&receipt)
    before=pipelines_created;CHECK(!INDEXED(301)&&pipelines_created==before+1&&receipt.pipeline_kind==FGO_VK_GUEST_PIPELINE_INDEXED_COLOR&&receipt.draw_ready&&!receipt.validation_only&&receipt.binding_count==3&&receipt.texture64_preflight_count==1);
    first=receipt.pipeline;CHECK(!INDEXED(301)&&receipt.pipeline==first&&pipelines_created==before+1);
    s.vertex_strides[15]=7;CHECK(!INDEXED(301)&&receipt.pipeline!=first&&pipelines_created==before+2);s.vertex_strides[15]=0;
    CHECK(!INDEXED(301)&&receipt.pipeline==first&&pipelines_created==before+2);
    fgo_vk_guest_pipeline_state good_ui=s;
    for(uint32_t k=0;k<14;++k){s=good_ui;switch(k){case 0:s.vertex_strides[0]=0;break;case 1:s.vertex_strides[0]=28;break;case 2:s.vertex_formats[1].normalized=1;break;case 3:s.vertex_formats[2].relative_offset=12;break;case 4:s.vertex_formats[0].binding=1;break;case 5:s.indexed_draw=0;break;case 6:s.capabilities|=1;break;case 7:s.capabilities|=1u<<2;break;case 8:s.capabilities|=1u<<3;break;case 9:s.depth_write=1;break;case 10:s.blend_source_alpha=1;break;case 11:s.color_mask=7;break;case 12:s.clip_depth=0x935f;break;case 13:s.validation_only=1;break;}CHECK(INDEXED(302+k)==FGO_UNAVAILABLE&&!receipt.pipeline&&pipelines_created==before+2);}
    s=good_ui;target.has_depth=1;CHECK(INDEXED(316)==FGO_UNAVAILABLE);target.has_depth=0;
    target.color_formats[0]=VK_FORMAT_R8G8B8A8_SRGB;CHECK(INDEXED(317)==FGO_UNAVAILABLE);target.color_formats[0]=VK_FORMAT_R8G8B8A8_UNORM;
    target.color_count=0;CHECK(INDEXED(318)==FGO_UNAVAILABLE);target.color_count=1;
    snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%s%s%s",ui_vertex_prefix,ui_common,ui_vertex_io);CHECK(text(paths[0],ui_vertex_layout)&&INDEXED(319)==FGO_UNAVAILABLE&&!receipt.pipeline);
    snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%sVERTEX_CLIP_DEPTH\t2\t37726\t37727\n%s%s",ui_vertex_prefix,ui_common,ui_vertex_io);CHECK(text(paths[0],ui_vertex_layout)&&INDEXED(320)==FGO_INVALID);
    snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%s%s%s%s%s",ui_vertex_prefix,ui_clip,ui_clip,ui_common,ui_vertex_io);CHECK(text(paths[0],ui_vertex_layout)&&INDEXED(321)==FGO_INVALID);
    snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%s%s%s",ui_vertex_prefix,ui_clip,ui_vertex_io);CHECK(text(paths[0],ui_vertex_layout)&&INDEXED(322)==FGO_UNAVAILABLE);
    snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%s%sDESCRIPTOR\t0\t0\t6\t1\t63\towned_short\n%s",ui_vertex_prefix,ui_clip,ui_vertex_io);CHECK(text(paths[0],ui_vertex_layout)&&INDEXED(323)==FGO_UNAVAILABLE);
    snprintf(ui_vertex_layout,sizeof ui_vertex_layout,"%s%s%s%s",ui_vertex_prefix,ui_clip,ui_common,ui_vertex_io);CHECK(text(paths[0],ui_vertex_layout));
    char missing_sampler[4096];snprintf(missing_sampler,sizeof missing_sampler,"%sDESCRIPTOR\t1\t0\t7\t1\t16\towned_extra\n",ui_fragment);CHECK(text(paths[1],missing_sampler)&&INDEXED(324)==FGO_UNAVAILABLE);
    const char *ui_fragment_io=strstr(ui_fragment,"IO\t1");CHECK(ui_fragment_io);
    snprintf(missing_sampler,sizeof missing_sampler,"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t32\nDESCRIPTOR\t3\t1\t6\t1\t32\towned_long\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_sampler\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\nTEXTURE64_PREFLIGHT\t1\t0\t0\t16\t8\t16\t3\t1\t2\t96\t0\n%s",ui_fragment_io);
    CHECK(text(paths[1],missing_sampler)&&INDEXED(328)==FGO_UNAVAILABLE);
    snprintf(missing_sampler,sizeof missing_sampler,"FGO_SHADER_LAYOUT\t1\nREADY\t1\t1\nSTAGE\tfrag\nBLOCK\t3\t1\t0\nDESCRIPTOR\t2\t96\t1\t1\t0\towned_sampler\nSAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4\nHOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants\nTEXTURE64_PREFLIGHT\t2\t0\t0\t0\t8\t16\t4294967295\t4294967295\t2\t96\t0\n%s",ui_fragment_io);
    CHECK(text(paths[1],missing_sampler)&&INDEXED(329)==FGO_UNAVAILABLE);
    CHECK(text(paths[1],ui_fragment));denied_vertex_format=VK_FORMAT_R8G8B8A8_USCALED;CHECK(INDEXED(325)==FGO_UNAVAILABLE);denied_vertex_format=VK_FORMAT_UNDEFINED;
    e.properties.limits.maxVertexInputBindingStride=23;/* Reopen after close below: environment is copied by open. */
    fail_pipeline=1;destroyed_before=sets_destroyed;CHECK(INDEXED(326)==FGO_DRIVER_ERROR&&!receipt.pipeline&&sets_destroyed==destroyed_before+4);fail_pipeline=0;
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&stats.created==2&&stats.destroyed==2&&stats.failed==1&&!stats.live&&stats.native_pipeline_handles_created==stats.native_pipeline_handles_released&&stats.descriptor_layouts_created==stats.descriptor_layouts_released&&stats.pipeline_layouts_created==stats.pipeline_layouts_released);
    CHECK(!fgo_vk_guest_pipelines_open(&e,&g)&&INDEXED(327)==FGO_UNAVAILABLE&&!receipt.pipeline);
    CHECK(!fgo_vk_guest_pipelines_close_report(g,&stats)&&!stats.created&&!stats.live);
    /* A real reflected DrawIndex can compile/link, but no existing direct draw
       executor is permitted to invent an original multi-draw identity. */
    const char *draw_id="DRAW_ID_ABI\t1\t4426\n";
    char draw_vertex[4096];snprintf(draw_vertex,sizeof draw_vertex,"%s%s",vertex,draw_id);
    expected_indexed_color=expected_texture64=expected_explicit_formats=expected_vertex_bindings=expected_attributes=0;expected_stages=1;
    s=good_ui;s.validation_only=1;s.indexed_draw=0;s.validation_vertex_format_count=0;s.capabilities=1|(1u<<2);s.cull_face=0x405;s.depth_write=1;s.depth_function=0x203;
    e.properties.limits.maxVertexInputBindingStride=2048;
    CHECK(text(paths[0],draw_vertex)&&!fgo_vk_guest_pipelines_open(&e,&g));before=sets_created;
    CHECK(VERTEX_ONLY(901)==FGO_UNAVAILABLE&&!receipt.pipeline&&sets_created==before);
    CHECK(!fgo_vk_guest_pipelines_close(g));e.enabled_features11.shaderDrawParameters=1;
    CHECK(!fgo_vk_guest_pipelines_open(&e,&g)&&!VERTEX_ONLY(902)&&receipt.validation_only&&!receipt.draw_ready);
    snprintf(draw_vertex,sizeof draw_vertex,"%s%s%s",vertex,draw_id,draw_id);CHECK(text(paths[0],draw_vertex)&&VERTEX_ONLY(903)==FGO_INVALID);
    snprintf(draw_vertex,sizeof draw_vertex,"%sDRAW_ID_ABI\t2\t4426\n",vertex);CHECK(text(paths[0],draw_vertex)&&VERTEX_ONLY(904)==FGO_INVALID);
    CHECK(!fgo_vk_guest_pipelines_close(g));
    expected_indexed_color=expected_texture64=expected_explicit_formats=expected_vertex_bindings=1;expected_attributes=3;expected_stages=2;
    s=good_ui;snprintf(draw_vertex,sizeof draw_vertex,"%s%s%s%s%s",ui_vertex_prefix,ui_clip,ui_common,ui_vertex_io,draw_id);
    CHECK(text(paths[0],draw_vertex)&&text(paths[1],ui_fragment)&&!fgo_vk_guest_pipelines_open(&e,&g));before=sets_created;
    CHECK(INDEXED(905)==FGO_UNAVAILABLE&&!receipt.pipeline&&sets_created==before);
    CHECK(!fgo_vk_guest_pipelines_close(g));
    const char *original_token="ORIGINAL_UBO_TOKEN\t1\t1\t96\t8\t112\t0\t1\t2\t97\t0\n";
    const char *wind_descriptors="DESCRIPTOR\t0\t1\t6\t1\t96\towned_shadow\nDESCRIPTOR\t2\t97\t1\t1\t0\towned_wind\nSAMPLED_IMAGE\t2\t97\t1\t0\t0\t0\tfloat\t4\n";
    s.validation_only=1;s.indexed_draw=0;s.validation_vertex_format_count=0;s.capabilities=1|(1u<<2);s.cull_face=0x405;s.depth_write=1;s.depth_function=0x203;
    expected_indexed_color=expected_texture64=expected_explicit_formats=expected_vertex_bindings=expected_attributes=0;expected_stages=1;expected_original_ubo_token=1;
    snprintf(draw_vertex,sizeof draw_vertex,"%s%s%s",vertex,wind_descriptors,original_token);
    CHECK(text(paths[0],draw_vertex)&&!fgo_vk_guest_pipelines_open(&e,&g)&&!VERTEX_ONLY(906)&&receipt.binding_count==2&&receipt.validation_only&&!receipt.draw_ready);
    before=sets_created;
    snprintf(draw_vertex,sizeof draw_vertex,"%s%s",vertex,original_token);CHECK(text(paths[0],draw_vertex)&&VERTEX_ONLY(907)==FGO_INVALID&&sets_created==before);
    snprintf(draw_vertex,sizeof draw_vertex,"%s%s%s%s",vertex,wind_descriptors,original_token,original_token);CHECK(text(paths[0],draw_vertex)&&VERTEX_ONLY(908)==FGO_INVALID&&sets_created==before);
    snprintf(draw_vertex,sizeof draw_vertex,"%s%sORIGINAL_UBO_TOKEN\t2\t1\t96\t8\t112\t0\t1\t2\t97\t0\n",vertex,wind_descriptors);CHECK(text(paths[0],draw_vertex)&&VERTEX_ONLY(909)==FGO_INVALID&&sets_created==before);
    CHECK(!fgo_vk_guest_pipelines_close(g));
    s=good_ui;expected_original_ubo_token=0;expected_indexed_color=expected_texture64=expected_explicit_formats=expected_vertex_bindings=1;expected_attributes=3;expected_stages=2;
    snprintf(draw_vertex,sizeof draw_vertex,"%s%s%s%s%s",ui_vertex_prefix,ui_clip,ui_common,ui_vertex_io,original_token);
    CHECK(text(paths[0],draw_vertex)&&!fgo_vk_guest_pipelines_open(&e,&g));before=sets_created;
    CHECK(INDEXED(910)==FGO_UNAVAILABLE&&!receipt.pipeline&&sets_created==before);
    CHECK(!fgo_vk_guest_pipelines_close(g));
    expected_indexed_color=expected_texture64=expected_explicit_formats=expected_vertex_bindings=expected_attributes=0;expected_stages=2;
    s.validation_only=1;s.indexed_draw=0;s.validation_vertex_format_count=0;s.capabilities=1|(1u<<2);s.cull_face=0x405;s.depth_write=1;s.depth_function=0x203;
    const char *wide_out="IO\t3\t1\t1\tuint\t8\t1\t1\t0\towned_key\n";
    const char *wide_in="IO\t1\t1\t1\tuint\t8\t1\t1\t0\towned_key\n";
    char wide_fragment[4096];snprintf(draw_vertex,sizeof draw_vertex,"%s%s",vertex,wide_out);snprintf(wide_fragment,sizeof wide_fragment,"%s%s",fragment,wide_in);
    CHECK(text(paths[0],draw_vertex)&&text(paths[1],wide_fragment)&&!fgo_vk_guest_pipelines_open(&e,&g));before=sets_created;
    CHECK(VALIDATE(911)==FGO_UNAVAILABLE&&!receipt.pipeline&&sets_created==before);CHECK(!fgo_vk_guest_pipelines_close(g));
    e.enabled_features.shaderInt64=1;e.properties.limits.maxVertexOutputComponents=e.properties.limits.maxFragmentInputComponents=8;
    CHECK(!fgo_vk_guest_pipelines_open(&e,&g)&&!VALIDATE(912)&&receipt.validation_only&&!receipt.draw_ready);
    before=sets_created;snprintf(wide_fragment,sizeof wide_fragment,"%sIO\t1\t1\t1\tuint\t8\t1\t0\t0\towned_key\n",fragment);
    CHECK(text(paths[1],wide_fragment)&&VALIDATE(913)==FGO_UNAVAILABLE&&sets_created==before);
    snprintf(wide_fragment,sizeof wide_fragment,"%sIO\t1\t1\t1\tuint\t8\t1\t1\t1\towned_key\n",fragment);
    CHECK(text(paths[1],wide_fragment)&&VALIDATE(914)==FGO_UNAVAILABLE&&sets_created==before);
    snprintf(wide_fragment,sizeof wide_fragment,"%sIO\t3\t1\t1\tuint\t8\t1\t1\t0\towned_key\n",fragment);
    CHECK(text(paths[1],wide_fragment)&&VALIDATE(915)==FGO_UNAVAILABLE&&sets_created==before);
    CHECK(!fgo_vk_guest_pipelines_close(g));e.properties.limits.maxVertexOutputComponents=7;
    snprintf(wide_fragment,sizeof wide_fragment,"%s%s",fragment,wide_in);
    CHECK(text(paths[1],wide_fragment)&&!fgo_vk_guest_pipelines_open(&e,&g)&&VALIDATE(916)==FGO_UNAVAILABLE&&!receipt.pipeline);
    CHECK(!fgo_vk_guest_pipelines_close(g));
    puts("PASS owned pipeline callback contract; GPU validation not performed by this fixture");return 0;
}
