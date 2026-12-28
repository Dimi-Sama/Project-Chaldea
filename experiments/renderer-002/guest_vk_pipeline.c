/* Real pipeline creation for an explicit validation target; no draw, resource
   substitution or status fabrication. All handles remain service-owned. */
#include "guest_vk_pipeline.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIPELINE_LIMIT 2048
#define BINDING_LIMIT 128
#define IO_LIMIT 128
#define SET_LIMIT 4
/* Vertex, tessellation control, tessellation evaluation, fragment. Actual
   draw routes still take one vertex and one fragment stage only. */
#define STAGE_LIMIT 4
typedef struct {uint32_t storage,location,span,scalar_bytes,components,flat,no_perspective;char kind[8];} shader_io;
typedef struct {
    uint32_t program,stage_count,draw_kind;VkShaderStageFlagBits stages[STAGE_LIMIT];VkShaderModule modules[STAGE_LIMIT];
    fgo_vk_guest_pipeline_state state;VkRenderPass pass;VkFormat color,depth;VkSampleCountFlagBits samples;
} pipeline_key;
static uint64_t key_fingerprint(const pipeline_key *key){const unsigned char *bytes=(const unsigned char *)key;uint64_t value=UINT64_C(14695981039346656037);for(size_t i=0;i<sizeof *key;++i){value^=bytes[i];value*=UINT64_C(1099511628211);}return value;}
typedef struct {
    uint32_t used;pipeline_key key;fgo_vk_guest_pipeline_receipt receipt;
    fgo_vk_guest_pipeline_binding bindings[BINDING_LIMIT];
    fgo_vk_guest_texture64_preflight tokens[FGO_VK_GUEST_TEXTURE64_LIMIT];uint32_t token_count;
    uint32_t host_token_bytes;
    VkShaderStageFlags host_token_stage;
    fgo_vk_guest_sampled_image images[BINDING_LIMIT];uint32_t image_count;
} pipeline_entry;
struct fgo_vk_guest_pipelines {
    fgo_vk_guest_environment env;pipeline_entry *entries;VkPipelineCache cache;
    fgo_vk_guest_pipeline_stats stats;
    PFN_vkCreatePipelineCache create_cache;PFN_vkDestroyPipelineCache destroy_cache;
    PFN_vkCreateDescriptorSetLayout create_set;PFN_vkDestroyDescriptorSetLayout destroy_set;
    PFN_vkCreatePipelineLayout create_layout;PFN_vkDestroyPipelineLayout destroy_layout;
    PFN_vkCreateGraphicsPipelines create_pipeline;PFN_vkDestroyPipeline destroy_pipeline;
    PFN_vkCreateComputePipelines create_compute;
    PFN_vkQueueWaitIdle wait;
};
static fgo_status unavailable(fgo_vk_guest_pipelines *g,const char *why){++g->stats.unavailable;fgo_log(g->env.diagnostics,2,why);return FGO_UNAVAILABLE;}
static int number(const char *text,uint64_t *value){char *end;errno=0;if(!*text||*text=='-')return 0;unsigned long long n=strtoull(text,&end,10);if(errno||*end)return 0;*value=(uint64_t)n;return 1;}
static int split(char *line,char **words,uint32_t capacity){uint32_t n=0;char *start=line;for(char *p=line;;++p){if(*p=='\t'||*p=='\n'||*p=='\r'||!*p){char c=*p;*p=0;if(n==capacity)return -1;words[n++]=start;if(c!='\t')break;start=p+1;}}return (int)n;}
static int feature_enabled(const fgo_vk_guest_environment *e,const char *name){
#define CORE(n) if(!strcmp(name,#n))return e->enabled_features.n!=0
    CORE(shaderInt64);CORE(shaderFloat64);CORE(shaderInt16);CORE(geometryShader);CORE(tessellationShader);
    CORE(vertexPipelineStoresAndAtomics);CORE(fragmentStoresAndAtomics);
    CORE(shaderUniformBufferArrayDynamicIndexing);CORE(shaderSampledImageArrayDynamicIndexing);
    CORE(shaderStorageBufferArrayDynamicIndexing);CORE(shaderStorageImageArrayDynamicIndexing);
    CORE(shaderStorageImageReadWithoutFormat);CORE(shaderStorageImageWriteWithoutFormat);
    CORE(shaderImageGatherExtended);CORE(shaderClipDistance);
#undef CORE
    if(!strcmp(name,"shaderSampledImageArrayNonUniformIndexing"))return e->enabled_features12.shaderSampledImageArrayNonUniformIndexing!=0;
    if(!strcmp(name,"bufferDeviceAddress"))return e->enabled_features12.bufferDeviceAddress!=0;
    if(!strcmp(name,"shaderDrawParameters"))return e->enabled_features11.shaderDrawParameters!=0;
    if(!strcmp(name,"shaderFloat16"))return e->enabled_features12.shaderFloat16!=0;
    if(!strcmp(name,"shaderInt8"))return e->enabled_features12.shaderInt8!=0;
    return 0;
}
static const char *stage_name(VkShaderStageFlagBits stage){return stage==VK_SHADER_STAGE_VERTEX_BIT?"vert":stage==VK_SHADER_STAGE_FRAGMENT_BIT?"frag":stage==VK_SHADER_STAGE_COMPUTE_BIT?"comp":stage==VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT?"tesc":stage==VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT?"tese":NULL;}
static fgo_status parse_layout(fgo_vk_guest_pipelines *g,const char *path,VkShaderStageFlagBits stage,
    fgo_vk_guest_pipeline_binding *bindings,uint32_t *binding_count,shader_io *ios,uint32_t *io_count,uint32_t *local_size,fgo_vk_guest_texture64_preflight *tokens,uint32_t *token_count,fgo_vk_guest_sampled_image *images,uint32_t *image_count,uint32_t *host_token_bytes,VkShaderStageFlags *host_token_stage,uint64_t *workgroup_bytes,uint32_t *clip_variant,uint32_t actual_draw){
    FILE *f=fopen(path,"rb");if(!f)return FGO_IO_ERROR;char line[2048];int header=0,ready=0,stage_seen=0;fgo_status result=FGO_OK;
    uint32_t block_seen=0,loose_seen=0,workgroup_seen=0,clip_seen=0,draw_id_seen=0,original_token_seen=0,handle_table_seen=0;uint64_t block_set=0,block_binding=0,block_bytes=0;
    uint32_t lines=0;while(fgets(line,sizeof line,f)){
        if(++lines>1024||(!strchr(line,'\n')&&!feof(f))){result=FGO_INVALID;break;}
        char *w[24];int n=split(line,w,24);if(n<1){result=FGO_INVALID;break;}
        if(!header){if(n!=2||strcmp(w[0],"FGO_SHADER_LAYOUT")||strcmp(w[1],"1")){result=FGO_INVALID;break;}header=1;continue;}
        if(!strcmp(w[0],"READY")){if(n!=3||ready||strcmp(w[1],"1")||strcmp(w[2],"1")){result=FGO_UNAVAILABLE;break;}ready=1;}
        else if(!strcmp(w[0],"STAGE")){if(n!=2||stage_seen||strcmp(w[1],stage_name(stage))){result=FGO_INVALID;break;}stage_seen=1;}
        else if(!strcmp(w[0],"VERTEX_CLIP_DEPTH")){if(n!=4||clip_seen||stage!=VK_SHADER_STAGE_VERTEX_BIT||strcmp(w[1],"1")||strcmp(w[2],"37726")||strcmp(w[3],"37727")){result=FGO_INVALID;break;}clip_seen=1;if(clip_variant)*clip_variant=1;}
        else if(!strcmp(w[0],"DRAW_ID_ABI")){if(n!=3||draw_id_seen++||stage!=VK_SHADER_STAGE_VERTEX_BIT||strcmp(w[1],"1")||strcmp(w[2],"4426")){result=FGO_INVALID;break;}if(!g->env.enabled_features11.shaderDrawParameters||actual_draw){result=FGO_UNAVAILABLE;break;}/* Compilation/link proof only. Current direct draw executors cannot supply an unproved original DrawIndex sequence. */}
        else if(!strcmp(w[0],"ORIGINAL_UBO_TOKEN")){const char *expected[]={"1","1","96","8","112","0","1","2","97","0"};if(n!=11||original_token_seen++||stage!=VK_SHADER_STAGE_VERTEX_BIT){result=FGO_INVALID;break;}for(uint32_t k=0;k<10;++k)if(strcmp(w[k+1],expected[k])){result=FGO_INVALID;break;}if(result)break;if(actual_draw){result=FGO_UNAVAILABLE;break;}/* Original UBO token source is independent of loose uniforms. Link only; a future binder must validate the full112-byte snapshot and resident full64 tuple. */}
        else if(!strcmp(w[0],"HANDLE_TABLE")){
            /* Full64 handle table, contract 1: set2 key table binding103 and
               4096-slot sampler arrays at bindings98..102. Module and link
               proof only: no binder fills the table yet, so every actual draw
               route rejects a program that consumes it. */
            if(n!=5||handle_table_seen++||strcmp(w[1],"1")||strcmp(w[2],"2")||strcmp(w[3],"103")||strcmp(w[4],"4096")){result=FGO_INVALID;break;}
            if(!g->env.enabled_features12.shaderSampledImageArrayNonUniformIndexing||!g->env.enabled_features.shaderSampledImageArrayDynamicIndexing||!g->env.enabled_features.shaderInt64||actual_draw){result=FGO_UNAVAILABLE;break;}
        }
        else if(!strcmp(w[0],"FEATURE")){if(n!=3||strcmp(w[2],"1")||!feature_enabled(&g->env,w[1])){result=FGO_UNAVAILABLE;break;}}
        else if(!strcmp(w[0],"BLOCK")){if(n!=4||block_seen||!number(w[1],&block_set)||!number(w[2],&block_binding)||!number(w[3],&block_bytes)){result=FGO_INVALID;break;}block_seen=1;/* Descriptor record is authoritative; this row describes loose allocation. */}
        else if(!strcmp(w[0],"HOST_TOKEN_STORAGE")){if(n!=10||(stage!=VK_SHADER_STAGE_FRAGMENT_BIT&&stage!=VK_SHADER_STAGE_VERTEX_BIT)||!host_token_bytes||!host_token_stage||(*host_token_stage&stage)||(*host_token_bytes&&*host_token_bytes!=16)||!block_seen||loose_seen||block_set!=3||block_binding!=(stage==VK_SHADER_STAGE_VERTEX_BIT?0u:1u)||block_bytes||strcmp(w[1],"1")||strcmp(w[2],"0")||strcmp(w[3],"1")||strcmp(w[4],"16")||strcmp(w[5],"16")||strcmp(w[6],"float")||strcmp(w[7],"4")||strcmp(w[8],"4")||strcmp(w[9],"g_constants")){result=FGO_INVALID;break;}*host_token_bytes=16;*host_token_stage|=stage;}
        else if(!strcmp(w[0],"LOOSE")){if(n!=17||(host_token_bytes&&*host_token_bytes&&host_token_stage&&(*host_token_stage&stage))){result=FGO_INVALID;break;}++loose_seen;/* Uniform data is never created here. */}
        else if(!strcmp(w[0],"SAMPLED_IMAGE")){uint64_t v[7];const uint32_t columns[]={1,2,3,4,5,6,8};if(n!=9||!images||!image_count||*image_count==BINDING_LIMIT){result=FGO_INVALID;break;}for(uint32_t k=0;k<7;++k)if(!number(w[columns[k]],&v[k])||v[k]>UINT32_MAX){result=FGO_INVALID;break;}if(result)break;
            uint32_t kind=!strcmp(w[7],"float")?FGO_VK_GUEST_SAMPLED_FLOAT:!strcmp(w[7],"int")?FGO_VK_GUEST_SAMPLED_INT:!strcmp(w[7],"uint")?FGO_VK_GUEST_SAMPLED_UINT:0;
            if(v[0]>=SET_LIMIT||v[2]>6||v[3]>1||v[4]>1||v[5]>2||!kind||(v[6]!=2&&v[6]!=4&&v[6]!=8)){result=FGO_INVALID;break;}
            uint32_t found=0;for(uint32_t k=0;k<*binding_count;++k)if(bindings[k].set==v[0]&&bindings[k].binding==v[1]&&(bindings[k].stages&stage)&&(bindings[k].type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER||bindings[k].type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE||bindings[k].type==VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER))++found;if(found!=1){result=FGO_INVALID;break;}
            uint32_t duplicate=0;for(uint32_t k=0;k<*image_count;++k)if(images[k].set==v[0]&&images[k].binding==v[1]){fgo_vk_guest_sampled_image *i=&images[k];if(i->dimension!=v[2]||i->arrayed!=v[3]||i->multisampled!=v[4]||i->depth!=v[5]||i->scalar_kind!=kind||i->scalar_bytes!=v[6])result=FGO_INVALID;duplicate=1;break;}if(result)break;if(!duplicate)images[(*image_count)++]=(fgo_vk_guest_sampled_image){(uint32_t)v[0],(uint32_t)v[1],(uint32_t)v[2],(uint32_t)v[3],(uint32_t)v[4],(uint32_t)v[5],kind,(uint32_t)v[6]};}
        else if(!strcmp(w[0],"TEXTURE64_PREFLIGHT")){uint64_t v[11];if(n!=12||(stage!=VK_SHADER_STAGE_FRAGMENT_BIT&&stage!=VK_SHADER_STAGE_VERTEX_BIT)||!tokens||!token_count||*token_count>=FGO_VK_GUEST_TEXTURE64_LIMIT){result=FGO_INVALID;break;}for(uint32_t k=0;k<11;++k)if(!number(w[k+1],&v[k])||v[k]>UINT32_MAX){result=FGO_INVALID;break;}if(result)break;
            uint32_t host=v[0]==2;
            uint32_t shared=host&&*token_count==1&&tokens[0].storage_kind==FGO_VK_GUEST_TOKEN_HOST_GL&&!(tokens[0].compatible_stages&stage)&&host_token_stage&&*host_token_stage==(VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT);
            if(*token_count&&tokens[0].stage!=stage&&!shared){result=FGO_UNAVAILABLE;break;}
            if((v[0]!=1&&!host)||v[1]||v[2]!=(shared?0u:*token_count)||v[4]!=8||v[5]!=16||(!host&&(stage!=VK_SHADER_STAGE_FRAGMENT_BIT||v[6]!=3||v[7]!=1))||(host&&(v[6]!=UINT32_MAX||v[7]!=UINT32_MAX||v[2]||v[3]||!host_token_bytes||*host_token_bytes!=16||!host_token_stage||!(*host_token_stage&stage)))||v[8]!=2||v[9]!=96||v[10]!=v[2]||(*token_count&&!shared&&v[3]!=(uint64_t)tokens[0].uniform_offset+16*v[2])){result=FGO_INVALID;break;}
            uint32_t sampler=0,uniform=0;for(uint32_t k=0;k<*binding_count;++k){fgo_vk_guest_pipeline_binding *b=&bindings[k];if(b->set==2&&b->binding==96&&b->type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&b->count>=1&&b->count<=FGO_VK_GUEST_TEXTURE64_LIMIT&&v[2]<b->count&&(b->stages&stage)&&(!host||b->count==1))++sampler;if(b->set==3&&b->binding==1&&b->type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->count==1&&b->minimum_bytes>=v[3]+16&&(b->stages&stage))++uniform;}if(sampler!=1||(!host&&uniform!=1)||(host&&uniform)){result=FGO_INVALID;break;}
            if(shared){fgo_vk_guest_texture64_preflight *old=&tokens[0];if(old->gl_location||old->array_element||old->uniform_offset||old->token_bytes!=8||old->array_stride!=16||old->uniform_set!=UINT32_MAX||old->uniform_binding!=UINT32_MAX||old->set!=2||old->binding!=96||old->consumer_slot||old->host_storage_bytes!=16){result=FGO_UNAVAILABLE;break;}old->compatible_stages|=stage;}
            else tokens[(*token_count)++]=(fgo_vk_guest_texture64_preflight){0,(uint32_t)v[2],(uint32_t)v[3],8,16,(uint32_t)v[6],(uint32_t)v[7],2,96,(uint32_t)v[10],host?FGO_VK_GUEST_TOKEN_HOST_GL:FGO_VK_GUEST_TOKEN_NATIVE_UBO,host?16:0,stage,stage};}
        else if(!strcmp(w[0],"LOCAL_SIZE")){uint64_t v[3];if(n!=4||stage!=VK_SHADER_STAGE_COMPUTE_BIT||!local_size||local_size[0]){result=FGO_INVALID;break;}for(uint32_t k=0;k<3;++k)if(!number(w[k+1],&v[k])||!v[k]||v[k]>UINT32_MAX){result=FGO_INVALID;break;}if(result)break;for(uint32_t k=0;k<3;++k)local_size[k]=(uint32_t)v[k];}
        else if(!strcmp(w[0],"WORKGROUP_MEMORY")){if(n!=3||stage!=VK_SHADER_STAGE_COMPUTE_BIT||!workgroup_bytes||workgroup_seen||strcmp(w[1],"1")||!number(w[2],workgroup_bytes)||*workgroup_bytes>UINT32_MAX){result=FGO_INVALID;break;}workgroup_seen=1;}
        else if(!strcmp(w[0],"RESOURCE_MAPPING")){uint64_t v[4];if(n!=7){result=FGO_INVALID;break;}for(uint32_t k=0;k<4;++k)if(!number(w[k+2],&v[k])){result=FGO_INVALID;break;}if(result)break;
            uint32_t set,offset;VkDescriptorType type;if(!strcmp(w[1],"UBO")){set=0;offset=0;type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;}else if(!strcmp(w[1],"SSBO")){set=1;offset=0;type=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;}else if(!strcmp(w[1],"SAMPLED")){set=2;offset=0;type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;}else if(!strcmp(w[1],"IMAGE")){set=2;offset=48;type=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;}else{result=FGO_INVALID;break;}
            if(v[0]>65535||((set==2)&&v[0]>=48)||v[1]!=set||v[2]!=v[0]+offset||v[3]>1){result=FGO_INVALID;break;}if(v[3]){uint32_t found=0;for(uint32_t k=0;k<*binding_count;++k)if(bindings[k].set==set&&bindings[k].binding==v[2]&&(bindings[k].type==type||(type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&bindings[k].type==VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER)||(type==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE&&bindings[k].type==VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER)))++found;if(found!=1){result=FGO_INVALID;break;}}/* Reverse GL mapping remains in the owned typed sidecar; binding/dispatch must consume it explicitly. */}
        else if(!strcmp(w[0],"STORAGE_RUNTIME")){uint64_t v[5];if(n!=7){result=FGO_INVALID;break;}for(uint32_t k=0;k<5;++k)if(!number(w[k+1],&v[k])){result=FGO_INVALID;break;}if(result)break;uint32_t found=0;for(uint32_t k=0;k<*binding_count;++k)if(bindings[k].set==v[0]&&bindings[k].binding==v[1]&&bindings[k].type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER&&bindings[k].minimum_bytes>=v[2])++found;if(found!=1||!v[3]||!v[4]||v[4]>v[3]||v[3]>g->env.properties.limits.maxStorageBufferRange){result=FGO_UNAVAILABLE;break;}/* Runtime extent is a later dispatch/binding gate, never supplied here. */}
        else if(!strcmp(w[0],"DESCRIPTOR")){
            uint64_t v[5];if(n!=7){result=FGO_INVALID;break;}for(uint32_t k=0;k<5;++k)if(!number(w[k+1],&v[k])){result=FGO_INVALID;break;}if(result)break;
            if(v[0]>=SET_LIMIT||v[1]>UINT32_MAX||v[2]>7||!v[3]||v[3]>4096){result=FGO_UNAVAILABLE;break;}
            uint32_t found=*binding_count;for(uint32_t k=0;k<*binding_count;++k)if(bindings[k].set==v[0]&&bindings[k].binding==v[1]){found=k;break;}
            if(found<*binding_count){fgo_vk_guest_pipeline_binding *b=&bindings[found];if(b->type!=(VkDescriptorType)v[2]||b->count!=v[3]||(b->stages&stage)){result=FGO_UNAVAILABLE;break;}b->stages|=stage;if(v[4]>b->minimum_bytes)b->minimum_bytes=v[4];}
            else{if(*binding_count==BINDING_LIMIT){result=FGO_UNAVAILABLE;break;}bindings[(*binding_count)++]=(fgo_vk_guest_pipeline_binding){(uint32_t)v[0],(uint32_t)v[1],(uint32_t)v[3],(VkDescriptorType)v[2],stage,v[4]};}
        }else if(!strcmp(w[0],"IO")){
            uint64_t v[7];if(n!=10||*io_count==IO_LIMIT){result=FGO_UNAVAILABLE;break;}
            /* storage,location,span,kind,scalarBytes,components,flat,noPerspective,name */
            const uint32_t columns[]={1,2,3,5,6,7,8};for(uint32_t k=0;k<7;++k)if(!number(w[columns[k]],&v[k])){result=FGO_INVALID;break;}if(result)break;
            if((v[0]!=1&&v[0]!=3)||v[1]>UINT32_MAX||v[2]!=1||(v[3]!=4&&v[3]!=8)||!v[4]||v[4]>4||v[5]>1||v[6]>1||strlen(w[4])>=8){result=FGO_UNAVAILABLE;break;}
            if(v[3]==8){uint32_t limit=stage==VK_SHADER_STAGE_VERTEX_BIT?g->env.properties.limits.maxVertexOutputComponents:g->env.properties.limits.maxFragmentInputComponents;
                if(strcmp(w[4],"uint")||v[4]!=1||v[5]!=1||v[6]||!((stage==VK_SHADER_STAGE_VERTEX_BIT&&v[0]==3)||(stage==VK_SHADER_STAGE_FRAGMENT_BIT&&v[0]==1))||!g->env.enabled_features.shaderInt64||v[1]>=limit/4||v[1]*4+2>limit||actual_draw){result=FGO_UNAVAILABLE;break;}
                /* A flat uint64 occupies two32-bit component slots. Link proof
                   retains the full value; actual token execution is unproved. */}
            shader_io *io=&ios[(*io_count)++];*io=(shader_io){(uint32_t)v[0],(uint32_t)v[1],(uint32_t)v[2],(uint32_t)v[3],(uint32_t)v[4],(uint32_t)v[5],(uint32_t)v[6],{0}};strcpy(io->kind,w[4]);
            if(strcmp(io->kind,"float")&&strcmp(io->kind,"int")&&strcmp(io->kind,"uint")){result=FGO_UNAVAILABLE;break;}
        }else{result=FGO_INVALID;break;}
    }
    if(ferror(f))result=FGO_IO_ERROR;if(fclose(f)&&!result)result=FGO_IO_ERROR;
    if(!result&&(!header||!ready||!stage_seen))result=FGO_INVALID;
    if(!result&&original_token_seen){uint32_t source=0,consumer=0;for(uint32_t k=0;k<*binding_count;++k){fgo_vk_guest_pipeline_binding *b=&bindings[k];if(b->set==0&&b->binding==1&&b->type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->count==1&&(b->stages&stage)&&b->minimum_bytes==96)++source;if(b->set==2&&b->binding==97&&b->type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&b->count==1&&(b->stages&stage))++consumer;}if(source!=1||consumer!=1)result=FGO_INVALID;}
    if(!result)for(uint32_t k=0;k<*binding_count;++k)if(bindings[k].set==2&&bindings[k].binding==96&&(bindings[k].stages&stage)&&(!token_count||*token_count!=bindings[k].count)){result=FGO_INVALID;break;}
    if(!result&&host_token_bytes&&*host_token_bytes){if(!host_token_stage||!token_count||*token_count!=1||tokens[0].storage_kind!=FGO_VK_GUEST_TOKEN_HOST_GL||tokens[0].compatible_stages!=*host_token_stage)result=FGO_INVALID;for(uint32_t k=0;k<*binding_count;++k)if(bindings[k].set==3&&((bindings[k].binding==0&&(*host_token_stage&VK_SHADER_STAGE_VERTEX_BIT))||(bindings[k].binding==1&&(*host_token_stage&VK_SHADER_STAGE_FRAGMENT_BIT)))){result=FGO_INVALID;break;}}
    return result;
}
static int compare(uint32_t gl,VkCompareOp *out){if(gl<0x200||gl>0x207)return 0;*out=(VkCompareOp)(gl-0x200);return 1;}
static int stencil(uint32_t gl,VkStencilOp *out){switch(gl){case 0:*out=VK_STENCIL_OP_ZERO;break;case 0x1e00:*out=VK_STENCIL_OP_KEEP;break;case 0x1e01:*out=VK_STENCIL_OP_REPLACE;break;case 0x1e02:*out=VK_STENCIL_OP_INCREMENT_AND_CLAMP;break;case 0x1e03:*out=VK_STENCIL_OP_DECREMENT_AND_CLAMP;break;case 0x150a:*out=VK_STENCIL_OP_INVERT;break;case 0x8507:*out=VK_STENCIL_OP_INCREMENT_AND_WRAP;break;case 0x8508:*out=VK_STENCIL_OP_DECREMENT_AND_WRAP;break;default:return 0;}return 1;}
static int blend(uint32_t gl,VkBlendFactor *out){switch(gl){case 0:*out=VK_BLEND_FACTOR_ZERO;break;case 1:*out=VK_BLEND_FACTOR_ONE;break;case 0x300:*out=VK_BLEND_FACTOR_SRC_COLOR;break;case 0x301:*out=VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;break;case 0x302:*out=VK_BLEND_FACTOR_SRC_ALPHA;break;case 0x303:*out=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;break;case 0x304:*out=VK_BLEND_FACTOR_DST_ALPHA;break;case 0x305:*out=VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;break;case 0x306:*out=VK_BLEND_FACTOR_DST_COLOR;break;case 0x307:*out=VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;break;case 0x308:*out=VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;break;default:return 0;}return 1;}
static int blend_op(uint32_t gl,VkBlendOp *out){switch(gl){case 0x8006:*out=VK_BLEND_OP_ADD;break;case 0x8007:*out=VK_BLEND_OP_MIN;break;case 0x8008:*out=VK_BLEND_OP_MAX;break;case 0x800a:*out=VK_BLEND_OP_SUBTRACT;break;case 0x800b:*out=VK_BLEND_OP_REVERSE_SUBTRACT;break;default:return 0;}return 1;}
static void destroy_entry(fgo_vk_guest_pipelines *g,pipeline_entry *e){
    if(e->receipt.pipeline){g->destroy_pipeline(g->env.device,e->receipt.pipeline,NULL);++g->stats.native_pipeline_handles_released;}
    if(e->receipt.layout){g->destroy_layout(g->env.device,e->receipt.layout,NULL);++g->stats.pipeline_layouts_released;}
    for(uint32_t i=0;i<SET_LIMIT;++i)if(e->receipt.descriptor_layouts[i]){g->destroy_set(g->env.device,e->receipt.descriptor_layouts[i],NULL);++g->stats.descriptor_layouts_released;}
    if(e->used){++g->stats.destroyed;--g->stats.live;}memset(e,0,sizeof *e);
}
static fgo_status idle(fgo_vk_guest_pipelines *g){if(g->env.flush_recording){fgo_status status=g->env.flush_recording(g->env.user);if(status)return status;}return g->wait(g->env.queue)==VK_SUCCESS?FGO_OK:FGO_DRIVER_ERROR;}
fgo_status fgo_vk_guest_pipelines_open(const fgo_vk_guest_environment *env,fgo_vk_guest_pipelines **out){
    if(!env||!out||env->version!=1||!env->device||!env->queue||!env->get_device_proc||!env->owner_thread||!env->owner_thread(env->user))return FGO_INVALID;*out=NULL;
    fgo_vk_guest_pipelines *g=calloc(1,sizeof *g);if(!g)return FGO_UNAVAILABLE;g->env=*env;g->entries=calloc(PIPELINE_LIMIT,sizeof *g->entries);if(!g->entries){free(g);return FGO_UNAVAILABLE;}
#define LOAD(field,type,name) g->field=(type)env->get_device_proc(env->device,name);if(!g->field){free(g->entries);free(g);return FGO_UNAVAILABLE;}
    LOAD(create_cache,PFN_vkCreatePipelineCache,"vkCreatePipelineCache");LOAD(destroy_cache,PFN_vkDestroyPipelineCache,"vkDestroyPipelineCache");
    LOAD(create_set,PFN_vkCreateDescriptorSetLayout,"vkCreateDescriptorSetLayout");LOAD(destroy_set,PFN_vkDestroyDescriptorSetLayout,"vkDestroyDescriptorSetLayout");
    LOAD(create_layout,PFN_vkCreatePipelineLayout,"vkCreatePipelineLayout");LOAD(destroy_layout,PFN_vkDestroyPipelineLayout,"vkDestroyPipelineLayout");
    LOAD(create_pipeline,PFN_vkCreateGraphicsPipelines,"vkCreateGraphicsPipelines");LOAD(destroy_pipeline,PFN_vkDestroyPipeline,"vkDestroyPipeline");LOAD(wait,PFN_vkQueueWaitIdle,"vkQueueWaitIdle");
    LOAD(create_compute,PFN_vkCreateComputePipelines,"vkCreateComputePipelines");
#undef LOAD
    VkPipelineCacheCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    if(g->create_cache(env->device,&info,NULL,&g->cache)!=VK_SUCCESS||!g->cache){if(g->cache)g->destroy_cache(env->device,g->cache,NULL);free(g->entries);free(g);return FGO_DRIVER_ERROR;}++g->stats.caches_created;*out=g;return FGO_OK;
}
static VkFormat vertex_format(const fgo_vk_guest_vertex_format *f){
    if(f->normalized)return VK_FORMAT_UNDEFINED;
    if(f->type==0x1406&&f->size>=1&&f->size<=4){
        static const VkFormat formats[]={VK_FORMAT_R32_SFLOAT,VK_FORMAT_R32G32_SFLOAT,VK_FORMAT_R32G32B32_SFLOAT,VK_FORMAT_R32G32B32A32_SFLOAT};
        return formats[f->size-1];
    }
    if(f->type==0x1401&&f->size==4)return VK_FORMAT_R8G8B8A8_USCALED;
    return VK_FORMAT_UNDEFINED;
}
static fgo_status prepare_graphics(fgo_vk_guest_pipelines *g,uint32_t program,const VkPipelineShaderStageCreateInfo *stages,uint32_t count,const char *const *paths,
    const fgo_vk_guest_pipeline_state *s,VkRenderPass pass,VkFormat color,VkFormat depth,VkSampleCountFlagBits samples,fgo_vk_guest_pipeline_receipt *out,uint32_t draw_kind){
    uint32_t depth_draw=draw_kind==FGO_VK_GUEST_PIPELINE_DEPTH,color_draw=draw_kind==FGO_VK_GUEST_PIPELINE_INDEXED_COLOR,actual_draw=draw_kind!=0;
    if(!g||!program||!stages||!paths||!s||!out||!g->env.owner_thread(g->env.user))return FGO_INVALID;memset(out,0,sizeof *out);++g->stats.requested;
    if(draw_kind>2||s->version!=1||s->validation_only!=(actual_draw?0u:1u)||!count||count>(actual_draw?2u:(uint32_t)STAGE_LIMIT)||!pass||(!actual_draw&&pass!=g->env.default_render_pass)||color!=(depth_draw?VK_FORMAT_UNDEFINED:VK_FORMAT_R8G8B8A8_UNORM)||depth!=(color_draw?VK_FORMAT_UNDEFINED:VK_FORMAT_D32_SFLOAT)||samples!=VK_SAMPLE_COUNT_1_BIT)return unavailable(g,"C23 pipeline: target validation/draw contract unsupported");
    /* Cube seamless bit11 is preserved in the key. It has no effect on the
       exclusively 2D sampled images proved below; cube images still fail. */
    if(depth_draw&&(count!=2||s->capabilities&~(1u|(1u<<8)|(1u<<11))||!(s->capabilities&1)||s->depth_function!=0x207||s->depth_write!=1||s->color_mask||s->clip_depth!=0x935f||s->line_width!=1||s->polygon_mode!=0x1b02||s->depth_bias_constant||s->depth_bias_slope||s->depth_bias_clamp))return unavailable(g,"C23 draw: only the exact initial depth-copy state is implemented");
    if(color_draw&&(count!=2||s->capabilities&~((1u<<1)|(1u<<11))||!(s->capabilities&(1u<<1))||s->depth_write||s->depth_function!=0x207||s->color_mask!=15||s->clip_depth!=0x935e||s->line_width!=1||s->polygon_mode!=0x1b02||s->depth_bias_constant||s->depth_bias_slope||s->depth_bias_clamp||s->blend_source_rgb!=0x302||s->blend_target_rgb!=0x303||s->blend_source_alpha!=0x302||s->blend_target_alpha!=0x303||s->blend_equation!=0x8006||s->validation_vertex_format_count!=16||s->validation_default_vertex_formats||s->vertex_strides[0]!=24))return unavailable(g,"C23 indexed draw: exact initial blended UI state required");
    if(s->topology!=4||s->indexed_draw!=(color_draw?1u:0u)||s->capabilities&~0xffffu||s->clip_origin!=0x8ca1||(s->clip_depth!=0x935e&&s->clip_depth!=0x935f)||s->color_mask>15||s->depth_write>1||s->validation_default_vertex_formats>1)return unavailable(g,"C23 pipeline: topology/indexed/clip/state contract unsupported");
    if(s->validation_vertex_format_count && (s->validation_vertex_format_count!=FGO_VK_GUEST_VERTEX_FORMAT_LIMIT || s->validation_default_vertex_formats))return unavailable(g,"C23 pipeline: explicit vertex format extent/proof invalid");
    for(uint32_t i=0;i<s->validation_vertex_format_count;++i)if(vertex_format(&s->vertex_formats[i])==VK_FORMAT_UNDEFINED||s->vertex_formats[i].binding>=FGO_VK_GUEST_VERTEX_FORMAT_LIMIT)return unavailable(g,"C23 pipeline: explicit vertex format/type/binding unsupported");
    if(s->capabilities&((1u<<4)|(1u<<10)|(1u<<14)))return unavailable(g,"C23 pipeline: stencil/clip-distance/sRGB semantics not established on default target");
    if(!isfinite(s->line_width)||s->line_width<=0||!isfinite(s->depth_bias_constant)||!isfinite(s->depth_bias_slope)||!isfinite(s->depth_bias_clamp))return FGO_INVALID;
    if((s->line_width!=1&&!g->env.enabled_features.wideLines)||((s->capabilities&(1u<<13))&&!g->env.enabled_features.depthClamp)||((s->capabilities&(1u<<12))&&s->depth_bias_clamp!=0&&!g->env.enabled_features.depthBiasClamp))return unavailable(g,"C23 pipeline: actual enabled raster feature unavailable");
    pipeline_key key={0};key.program=program;key.stage_count=count;key.draw_kind=draw_kind;key.state=*s;key.pass=pass;key.color=color;key.depth=depth;key.samples=samples;
    for(uint32_t i=0;i<count;++i){if(!stage_name(stages[i].stage)||stages[i].stage==VK_SHADER_STAGE_COMPUTE_BIT||!stages[i].module||!stages[i].pName||strcmp(stages[i].pName,"main")||stages[i].pSpecializationInfo||!paths[i]||(actual_draw&&(stages[i].pNext||stages[i].flags)))return unavailable(g,"C23 pipeline: attached stage or specialization unsupported");key.stages[i]=stages[i].stage;key.modules[i]=stages[i].module;}
    for(uint32_t i=0;i<count;++i)for(uint32_t j=i+1;j<count;++j)if(key.stages[i]==key.stages[j])return FGO_INVALID;
    uint32_t vertex=count,fragment=count,control=count,evaluation=count;
    for(uint32_t i=0;i<count;++i){if(stages[i].stage==VK_SHADER_STAGE_VERTEX_BIT)vertex=i;else if(stages[i].stage==VK_SHADER_STAGE_FRAGMENT_BIT)fragment=i;else if(stages[i].stage==VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT)control=i;else evaluation=i;}
    if(vertex==count)return unavailable(g,"C23 pipeline: a real vertex stage is required");
    /* Tessellation: link validation only, both stages together, on a device
       that has the feature. The patch size is GL's initial value 3; a draw
       must use the patch size current at that draw. */
    uint32_t tessellated=control<count||evaluation<count;
    if(tessellated&&(control==count||evaluation==count||actual_draw||!g->env.enabled_features.tessellationShader||g->env.properties.limits.maxTessellationPatchSize<3))return unavailable(g,"C23 pipeline: tessellation needs both stages, the device feature and a validation-only request");
    uint32_t producer=tessellated?evaluation:vertex;
    uint32_t slot=PIPELINE_LIMIT;for(uint32_t i=0;i<PIPELINE_LIMIT;++i){if(g->entries[i].used&&!memcmp(&g->entries[i].key,&key,sizeof key)){*out=g->entries[i].receipt;++g->stats.cache_hits;return FGO_OK;}if(!g->entries[i].used&&slot==PIPELINE_LIMIT)slot=i;}
    if(slot==PIPELINE_LIMIT)return unavailable(g,"C23 pipeline: native pipeline cache capacity reached");
    pipeline_entry *e=&g->entries[slot];e->key=key;static shader_io ios[STAGE_LIMIT][IO_LIMIT];uint32_t nio[STAGE_LIMIT]={0},bindings=0,clip_variant[STAGE_LIMIT]={0};
    for(uint32_t i=0;i<count;++i){fgo_status status=parse_layout(g,paths[i],stages[i].stage,e->bindings,&bindings,ios[i],&nio[i],NULL,e->tokens,&e->token_count,e->images,&e->image_count,&e->host_token_bytes,&e->host_token_stage,NULL,&clip_variant[i],actual_draw);if(status){memset(e,0,sizeof *e);if(status==FGO_UNAVAILABLE)return unavailable(g,"C23 pipeline: descriptor/feature/layout metadata unsupported");return status;}}
    if(color_draw&&!clip_variant[vertex]){memset(e,0,sizeof *e);return unavailable(g,"C23 indexed draw: proved negative-one-to-one VS clip variant required");}
    if(depth_draw&&clip_variant[vertex]){memset(e,0,sizeof *e);return unavailable(g,"C23 depth draw: clip variant incompatible with zero-to-one input");}
    VkVertexInputAttributeDescription attributes[IO_LIMIT];uint32_t attribute_count=0;
    VkVertexInputBindingDescription vertex_bindings[IO_LIMIT];uint32_t vertex_binding_count=0;
    for(uint32_t i=0;i<nio[vertex];++i)if(ios[vertex][i].storage==1){shader_io *input=&ios[vertex][i];
        /* Link validation with the fixed default formats takes the numeric
           class of each format from the shader input itself (integer inputs
           get an integer format). Actual draws still require float inputs. */
        uint32_t typed_default=!actual_draw&&s->validation_default_vertex_formats&&(!strcmp(input->kind,"int")||!strcmp(input->kind,"uint"));
        if((!s->validation_default_vertex_formats&&!s->validation_vertex_format_count)||(strcmp(input->kind,"float")&&!typed_default)||input->scalar_bytes!=4||input->span!=1||input->location>=g->env.properties.limits.maxVertexInputAttributes||attribute_count>=g->env.properties.limits.maxVertexInputAttributes){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: vertex format unknown, non-float or beyond device limits");}
        for(uint32_t k=0;k<attribute_count;++k)if(attributes[k].location==input->location){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: duplicate vertex attribute location");}
        fgo_vk_guest_vertex_format initial={4,0x1406,0,0,0};const fgo_vk_guest_vertex_format *format=&initial;
        if(s->validation_vertex_format_count){if(input->location>=s->validation_vertex_format_count){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: vertex input outside explicit format extent");}format=&s->vertex_formats[input->location];}
        if(color_draw){static const fgo_vk_guest_vertex_format expected[]={{3,0x1406,0,0,0},{4,0x1401,0,12,0},{2,0x1406,0,16,0}};static const uint32_t widths[]={3,4,2};if(input->location>=3||input->components!=widths[input->location]||memcmp(format,&expected[input->location],sizeof *format)){memset(e,0,sizeof *e);return unavailable(g,"C23 indexed draw: exact packed UI vertex input required");}}
        if(format->binding>=g->env.properties.limits.maxVertexInputBindings||format->relative_offset>g->env.properties.limits.maxVertexInputAttributeOffset){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: explicit vertex binding/offset exceeds actual device limits");}
        VkFormat native=typed_default?(!strcmp(input->kind,"int")?VK_FORMAT_R32G32B32A32_SINT:VK_FORMAT_R32G32B32A32_UINT):vertex_format(format);VkFormatProperties properties={0};
        if(!g->env.get_format_properties){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: vertex format capability query unavailable");}
        g->env.get_format_properties(g->env.physical,native,&properties);
        if(!(properties.bufferFeatures&VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: actual device lacks required vertex format");}
        attributes[attribute_count++]=(VkVertexInputAttributeDescription){input->location,format->binding,native,format->relative_offset};
        uint32_t present=0;for(uint32_t k=0;k<vertex_binding_count;++k)if(vertex_bindings[k].binding==format->binding)present=1;
        if(!present)vertex_bindings[vertex_binding_count++]=(VkVertexInputBindingDescription){format->binding,color_draw?s->vertex_strides[format->binding]:0,VK_VERTEX_INPUT_RATE_VERTEX};
    }
    if(attribute_count){
        if(depth_draw){memset(e,0,sizeof *e);return unavailable(g,"C23 draw: actual vertex bindings are not implemented for this pipeline");}
    }
    if(color_draw&&(attribute_count!=3||vertex_binding_count!=1||s->vertex_strides[0]>g->env.properties.limits.maxVertexInputBindingStride)){memset(e,0,sizeof *e);return unavailable(g,"C23 indexed draw: all three attributes and native stride capability required");}
    uint32_t fragment_outputs=0,alpha_at_zero=0;
    /* A fragment stage is optional. Do not synthesize one or alter the guest's
       rasterizer/depth state; validation still invokes actual native creation. */
    for(uint32_t i=0;fragment<count&&i<nio[fragment];++i){shader_io *input=&ios[fragment][i];if(input->storage==3){
        /* The reached depth-copy shader writes float32 vec4 location0 even
           though the actual subpass has zero color slots and ColorMask is0.
           Vulkan discards that output; retain the shader and create no color
           attachment. Other output locations/classes remain unsupported. */
        if(actual_draw&&(input->location||input->span!=1||input->scalar_bytes!=4||input->components!=4||strcmp(input->kind,"float"))){memset(e,0,sizeof *e);return unavailable(g,"C23 draw: only float32 vec4 output location0 is proved");}
        if(input->location>=g->env.properties.limits.maxFragmentOutputAttachments||(!input->location&&strcmp(input->kind,"float"))){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: fragment output class or device location limit incompatible");}
        for(uint32_t k=0;k<i;++k)if(ios[fragment][k].storage==3&&ios[fragment][k].location==input->location){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: duplicate fragment output location");}
        ++fragment_outputs;if(!input->location&&input->components==4)alpha_at_zero=1;
        /* Additional locations need no fabricated attachment: this validation
           pass has one colour target and unused output locations are discarded.
           A real draw still requires its exact target and draw-ready contract. */
        continue;}
        uint32_t found=0;for(uint32_t k=0;k<nio[producer];++k){shader_io *v=&ios[producer][k];if(v->storage==3&&v->location==input->location&&v->scalar_bytes==input->scalar_bytes&&v->components==input->components&&!strcmp(v->kind,input->kind)&&v->flat==input->flat&&v->no_perspective==input->no_perspective)++found;}
        if(found!=1){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: vertex/fragment interface mismatch");}}
    /* Every per-vertex input of a tessellation stage has exactly one output of
       the same location and type in the stage before it. */
    if(tessellated){const uint32_t pairs[2][2]={{control,vertex},{evaluation,control}};
        for(uint32_t pair=0;pair<2;++pair)for(uint32_t i=0;i<nio[pairs[pair][0]];++i){shader_io *input=&ios[pairs[pair][0]][i];if(input->storage!=1)continue;
            uint32_t found=0;for(uint32_t k=0;k<nio[pairs[pair][1]];++k){shader_io *v=&ios[pairs[pair][1]][k];if(v->storage==3&&v->location==input->location&&v->scalar_bytes==input->scalar_bytes&&v->components==input->components&&!strcmp(v->kind,input->kind))++found;}
            if(found!=1){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: tessellation stage interface mismatch");}}}
    if((s->capabilities&(1u<<7))&&!alpha_at_zero){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: alpha-to-coverage requires alpha output at location0");}
    if(depth_draw&&e->token_count){memset(e,0,sizeof *e);return unavailable(g,"C23 draw: texture64 execution is not implemented");}
    if(color_draw){
        uint32_t common=0,loose=0,sampler=0;for(uint32_t k=0;k<bindings;++k){fgo_vk_guest_pipeline_binding *b=&e->bindings[k];if(b->count!=1)continue;
            if(b->set==0&&b->binding==0&&b->type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->minimum_bytes==64&&b->stages==VK_SHADER_STAGE_VERTEX_BIT)++common;
            if(b->set==3&&b->binding==1&&b->type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->minimum_bytes==16&&b->stages==VK_SHADER_STAGE_FRAGMENT_BIT)++loose;
            if(b->set==2&&b->binding==96&&b->type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&!b->minimum_bytes&&b->stages==VK_SHADER_STAGE_FRAGMENT_BIT)++sampler;
        }
        fgo_vk_guest_texture64_preflight *token=&e->tokens[0];
        if(fragment_outputs!=1||bindings!=3||common!=1||loose!=1||sampler!=1||e->token_count!=1||e->host_token_bytes||token->storage_kind!=FGO_VK_GUEST_TOKEN_NATIVE_UBO||token->uniform_offset||token->uniform_set!=3||token->uniform_binding!=1||token->compatible_stages!=VK_SHADER_STAGE_FRAGMENT_BIT||e->image_count!=1){memset(e,0,sizeof *e);return unavailable(g,"C23 indexed draw: exact Common/loose/token descriptor contract required");}
    }
    if(actual_draw)for(uint32_t k=0;k<bindings;++k)if(e->bindings[k].type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER||e->bindings[k].type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE||e->bindings[k].type==VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER){uint32_t found=0;for(uint32_t j=0;j<e->image_count;++j){fgo_vk_guest_sampled_image *image=&e->images[j];if(image->set==e->bindings[k].set&&image->binding==e->bindings[k].binding&&image->dimension==1&&!image->arrayed&&!image->multisampled&&!image->depth&&image->scalar_kind==FGO_VK_GUEST_SAMPLED_FLOAT&&image->scalar_bytes==4)++found;}if(found!=1||e->bindings[k].type!=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER){memset(e,0,sizeof *e);return unavailable(g,"C23 draw: sampled image must prove nonshadow float32 2D nonarray/nonMS combined sampler");}}
    uint32_t counts[STAGE_LIMIT][8]={{0}},totals[8]={0};for(uint32_t i=0;i<bindings;++i){totals[e->bindings[i].type]+=e->bindings[i].count;for(uint32_t stage=0;stage<count;++stage)if(e->bindings[i].stages&stages[stage].stage)counts[stage][e->bindings[i].type]+=e->bindings[i].count;}
    const VkPhysicalDeviceLimits *limits=&g->env.properties.limits;
    if(limits->maxBoundDescriptorSets<SET_LIMIT){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: actual descriptor set limit below shader set3");}
    if(fragment<count&&fragment_outputs+counts[fragment][7]+counts[fragment][3]+counts[fragment][5]>limits->maxFragmentCombinedOutputResources){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: combined fragment output resource limit exceeded");}
    for(uint32_t i=0;i<count;++i)if(counts[i][6]>limits->maxPerStageDescriptorUniformBuffers||counts[i][7]>limits->maxPerStageDescriptorStorageBuffers||counts[i][0]+counts[i][1]>limits->maxPerStageDescriptorSamplers||counts[i][1]+counts[i][2]+counts[i][4]>limits->maxPerStageDescriptorSampledImages||counts[i][3]+counts[i][5]>limits->maxPerStageDescriptorStorageImages){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: actual per-stage descriptor limit exceeded");}
    if(totals[6]>limits->maxDescriptorSetUniformBuffers||totals[7]>limits->maxDescriptorSetStorageBuffers||totals[0]+totals[1]>limits->maxDescriptorSetSamplers||totals[1]+totals[2]+totals[4]>limits->maxDescriptorSetSampledImages||totals[3]+totals[5]>limits->maxDescriptorSetStorageImages){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: actual pipeline-layout descriptor limit exceeded");}
    for(uint32_t i=0;i<bindings;++i)if((e->bindings[i].type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&e->bindings[i].minimum_bytes>limits->maxUniformBufferRange)||(e->bindings[i].type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER&&e->bindings[i].minimum_bytes>limits->maxStorageBufferRange)){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: shader buffer span exceeds actual native limit");}
    if(s->line_width<limits->lineWidthRange[0]||s->line_width>limits->lineWidthRange[1]){memset(e,0,sizeof *e);return unavailable(g,"C23 pipeline: line width outside actual device range");}
    VkResult vk=VK_SUCCESS;for(uint32_t set=0;set<SET_LIMIT;++set){VkDescriptorSetLayoutBinding native[BINDING_LIMIT];uint32_t n=0;for(uint32_t i=0;i<bindings;++i)if(e->bindings[i].set==set){native[n++]=(VkDescriptorSetLayoutBinding){e->bindings[i].binding,e->bindings[i].type,e->bindings[i].count,e->bindings[i].stages,NULL};}
        VkDescriptorSetLayoutCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;info.bindingCount=n;info.pBindings=n?native:NULL;vk=g->create_set(g->env.device,&info,NULL,&e->receipt.descriptor_layouts[set]);if(e->receipt.descriptor_layouts[set])++g->stats.descriptor_layouts_created;if(vk!=VK_SUCCESS||!e->receipt.descriptor_layouts[set])goto native_failed;}
    VkPipelineLayoutCreateInfo layout={0};layout.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;layout.setLayoutCount=SET_LIMIT;layout.pSetLayouts=e->receipt.descriptor_layouts;
    vk=g->create_layout(g->env.device,&layout,NULL,&e->receipt.layout);if(e->receipt.layout)++g->stats.pipeline_layouts_created;if(vk!=VK_SUCCESS||!e->receipt.layout)goto native_failed;
    VkPipelineVertexInputStateCreateInfo vi={0};vi.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    if(attribute_count){vi.vertexBindingDescriptionCount=vertex_binding_count;vi.pVertexBindingDescriptions=vertex_bindings;vi.vertexAttributeDescriptionCount=attribute_count;vi.pVertexAttributeDescriptions=attributes;}
    VkPipelineInputAssemblyStateCreateInfo ia={0};ia.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;ia.topology=tessellated?VK_PRIMITIVE_TOPOLOGY_PATCH_LIST:VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;ia.primitiveRestartEnable=VK_FALSE;
    VkPipelineTessellationStateCreateInfo patches={0};patches.sType=VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;patches.patchControlPoints=3;
    VkPipelineViewportStateCreateInfo viewport={0};viewport.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;viewport.viewportCount=1;viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo raster={0};raster.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;raster.depthClampEnable=(s->capabilities>>13)&1;raster.rasterizerDiscardEnable=(s->capabilities>>9)&1;raster.lineWidth=s->line_width;
    if(s->polygon_mode==0x1b02)raster.polygonMode=VK_POLYGON_MODE_FILL;else if(g->env.enabled_features.fillModeNonSolid&&s->polygon_mode==0x1b01)raster.polygonMode=VK_POLYGON_MODE_LINE;else if(g->env.enabled_features.fillModeNonSolid&&s->polygon_mode==0x1b00)raster.polygonMode=VK_POLYGON_MODE_POINT;else goto unsupported_native_state;
    if(!(s->capabilities&(1u<<2)))raster.cullMode=VK_CULL_MODE_NONE;else if(s->cull_face==0x405)raster.cullMode=VK_CULL_MODE_BACK_BIT;else if(s->cull_face==0x404)raster.cullMode=VK_CULL_MODE_FRONT_BIT;else if(s->cull_face==0x408)raster.cullMode=VK_CULL_MODE_FRONT_AND_BACK;else goto unsupported_native_state;
    if(s->front_face==0x901)raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;else if(s->front_face==0x900)raster.frontFace=VK_FRONT_FACE_CLOCKWISE;else goto unsupported_native_state;
    raster.depthBiasEnable=(s->capabilities>>12)&1;raster.depthBiasConstantFactor=s->depth_bias_constant;raster.depthBiasSlopeFactor=s->depth_bias_slope;raster.depthBiasClamp=s->depth_bias_clamp;
    VkPipelineMultisampleStateCreateInfo ms={0};ms.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;ms.rasterizationSamples=samples;ms.alphaToCoverageEnable=(s->capabilities>>7)&1;
    VkPipelineDepthStencilStateCreateInfo ds={0};ds.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;ds.depthTestEnable=s->capabilities&1;ds.depthWriteEnable=s->depth_write;
    if(!compare(s->depth_function,&ds.depthCompareOp)||!compare(s->stencil_function,&ds.front.compareOp)||!stencil(s->stencil_fail,&ds.front.failOp)||!stencil(s->stencil_depth_fail,&ds.front.depthFailOp)||!stencil(s->stencil_pass,&ds.front.passOp))goto unsupported_native_state;
    ds.front.compareMask=s->stencil_mask;ds.front.writeMask=UINT32_MAX;ds.front.reference=(uint32_t)s->stencil_reference;ds.back=ds.front;
    VkPipelineColorBlendAttachmentState ba={0};ba.blendEnable=(s->capabilities>>1)&1;ba.colorWriteMask=s->color_mask;
    if(!blend(s->blend_source_rgb,&ba.srcColorBlendFactor)||!blend(s->blend_target_rgb,&ba.dstColorBlendFactor)||!blend(s->blend_source_alpha,&ba.srcAlphaBlendFactor)||!blend(s->blend_target_alpha,&ba.dstAlphaBlendFactor)||!blend_op(s->blend_equation,&ba.colorBlendOp))goto unsupported_native_state;ba.alphaBlendOp=ba.colorBlendOp;
    VkPipelineColorBlendStateCreateInfo cb={0};cb.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;cb.attachmentCount=depth_draw?0:1;cb.pAttachments=depth_draw?NULL:&ba;
    VkDynamicState values[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo dynamic={0};dynamic.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;dynamic.dynamicStateCount=2;dynamic.pDynamicStates=values;
    VkGraphicsPipelineCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;info.stageCount=count;info.pStages=stages;info.pVertexInputState=&vi;info.pInputAssemblyState=&ia;info.pTessellationState=tessellated?&patches:NULL;info.pViewportState=&viewport;info.pRasterizationState=&raster;info.pMultisampleState=&ms;info.pDepthStencilState=&ds;info.pColorBlendState=&cb;info.pDynamicState=&dynamic;info.layout=e->receipt.layout;info.renderPass=pass;info.subpass=0;
    vk=g->create_pipeline(g->env.device,g->cache,1,&info,NULL,&e->receipt.pipeline);if(e->receipt.pipeline)++g->stats.native_pipeline_handles_created;if(vk!=VK_SUCCESS||!e->receipt.pipeline)goto native_failed;
    e->used=1;e->receipt.cache_key=key_fingerprint(&key);e->receipt.program=program;e->receipt.validation_only=actual_draw?0:1;e->receipt.draw_ready=actual_draw;e->receipt.pipeline_kind=draw_kind;e->receipt.descriptor_set_count=SET_LIMIT;e->receipt.bindings=e->bindings;e->receipt.binding_count=bindings;
    e->receipt.texture64_preflight=e->tokens;e->receipt.texture64_preflight_count=e->token_count;
    e->receipt.sampled_images=e->images;e->receipt.sampled_image_count=e->image_count;
    ++g->stats.created;++g->stats.graphics_created;++g->stats.live;*out=e->receipt;return FGO_OK;
unsupported_native_state:destroy_entry(g,e);return unavailable(g,"C23 pipeline: fixed-function enum or enabled native feature unsupported");
native_failed:{char message[128];snprintf(message,sizeof message,"C23 native graphics pipeline creation failed: VkResult %d",vk);fgo_log(g->env.diagnostics,2,message);++g->stats.failed;destroy_entry(g,e);return FGO_DRIVER_ERROR;}
}
fgo_status fgo_vk_guest_pipelines_validate(fgo_vk_guest_pipelines *g,uint32_t program,const VkPipelineShaderStageCreateInfo *stages,uint32_t count,const char *const *paths,const fgo_vk_guest_pipeline_state *s,VkRenderPass pass,VkFormat color,VkFormat depth,VkSampleCountFlagBits samples,fgo_vk_guest_pipeline_receipt *out){return prepare_graphics(g,program,stages,count,paths,s,pass,color,depth,samples,out,0);}
fgo_status fgo_vk_guest_pipelines_prepare_draw(fgo_vk_guest_pipelines *g,uint32_t program,const VkPipelineShaderStageCreateInfo *stages,uint32_t count,const char *const *paths,const fgo_vk_guest_pipeline_state *s,const fgo_vk_guest_target *target,fgo_vk_guest_pipeline_receipt *out){
    if(!g||!target||!out||!g->env.owner_thread(g->env.user))return FGO_INVALID;memset(out,0,sizeof *out);
    if(!target->render_pass||!target->framebuffer||!target->width||!target->height||target->layers!=1||target->color_count||target->has_depth!=1||target->depth_format!=VK_FORMAT_D32_SFLOAT||target->depth_aspect!=VK_IMAGE_ASPECT_DEPTH_BIT)return unavailable(g,"C23 draw: only an actual one-layer D32 depth-only target is implemented");
    return prepare_graphics(g,program,stages,count,paths,s,target->render_pass,VK_FORMAT_UNDEFINED,target->depth_format,VK_SAMPLE_COUNT_1_BIT,out,1);
}
fgo_status fgo_vk_guest_pipelines_prepare_indexed(fgo_vk_guest_pipelines *g,uint32_t program,const VkPipelineShaderStageCreateInfo *stages,uint32_t count,const char *const *paths,const fgo_vk_guest_pipeline_state *s,const fgo_vk_guest_target *target,fgo_vk_guest_pipeline_receipt *out){
    if(!g||!target||!out||!g->env.owner_thread(g->env.user))return FGO_INVALID;memset(out,0,sizeof *out);
    if(!target->render_pass||!target->framebuffer||!target->width||!target->height||target->layers!=1||target->color_count!=1||target->color_formats[0]!=VK_FORMAT_R8G8B8A8_UNORM||target->has_depth||target->depth_format!=VK_FORMAT_UNDEFINED||target->depth_aspect)return unavailable(g,"C23 indexed draw: actual one-layer RGBA8 color-only target required");
    return prepare_graphics(g,program,stages,count,paths,s,target->render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_UNDEFINED,VK_SAMPLE_COUNT_1_BIT,out,FGO_VK_GUEST_PIPELINE_INDEXED_COLOR);
}
fgo_status fgo_vk_guest_pipelines_validate_compute(fgo_vk_guest_pipelines *g,uint32_t program,const VkPipelineShaderStageCreateInfo *stage,const char *path,fgo_vk_guest_pipeline_receipt *out){
    if(!g||!program||!stage||!path||!out||!g->env.owner_thread(g->env.user))return FGO_INVALID;memset(out,0,sizeof *out);++g->stats.requested;
    if(stage->stage!=VK_SHADER_STAGE_COMPUTE_BIT||!stage->module||!stage->pName||strcmp(stage->pName,"main")||stage->pSpecializationInfo||stage->pNext||stage->flags)return unavailable(g,"C23 compute: only the actual unspecialized main compute stage is supported");
    pipeline_key key={0};key.program=program;key.stage_count=1;key.stages[0]=stage->stage;key.modules[0]=stage->module;
    uint32_t slot=PIPELINE_LIMIT;for(uint32_t i=0;i<PIPELINE_LIMIT;++i){if(g->entries[i].used&&!memcmp(&g->entries[i].key,&key,sizeof key)){*out=g->entries[i].receipt;++g->stats.cache_hits;return FGO_OK;}if(!g->entries[i].used&&slot==PIPELINE_LIMIT)slot=i;}
    if(slot==PIPELINE_LIMIT)return unavailable(g,"C23 compute: native pipeline cache capacity reached");
    pipeline_entry *e=&g->entries[slot];e->key=key;shader_io ios[IO_LIMIT];uint32_t nio=0,bindings=0,local_size[3]={0};
    uint64_t workgroup_bytes=0;
    fgo_status status=parse_layout(g,path,VK_SHADER_STAGE_COMPUTE_BIT,e->bindings,&bindings,ios,&nio,local_size,NULL,NULL,e->images,&e->image_count,NULL,NULL,&workgroup_bytes,NULL,0);
    if(status){memset(e,0,sizeof *e);return status==FGO_UNAVAILABLE?unavailable(g,"C23 compute: descriptor/feature/layout metadata unsupported"):status;}
    const VkPhysicalDeviceLimits *limits=&g->env.properties.limits;uint64_t invocations=1;
    if(workgroup_bytes>limits->maxComputeSharedMemorySize){memset(e,0,sizeof *e);return unavailable(g,"C23 compute: reflected fixed workgroup allocation exceeds actual native limit");}
    if(nio||limits->maxBoundDescriptorSets<SET_LIMIT){memset(e,0,sizeof *e);return unavailable(g,"C23 compute: unexpected stage IO or descriptor-set limit");}
    for(uint32_t i=0;i<3;++i){if(!local_size[i]||local_size[i]>limits->maxComputeWorkGroupSize[i]||invocations>limits->maxComputeWorkGroupInvocations/local_size[i]){memset(e,0,sizeof *e);return unavailable(g,"C23 compute: actual compiled local size exceeds enabled device limits");}invocations*=local_size[i];}
    uint32_t counts[8]={0};uint64_t resources=0;
    for(uint32_t i=0;i<bindings;++i){fgo_vk_guest_pipeline_binding *b=&e->bindings[i];counts[b->type]+=b->count;resources+=b->count;
        if((b->type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER&&b->minimum_bytes>limits->maxUniformBufferRange)||(b->type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER&&b->minimum_bytes>limits->maxStorageBufferRange)){memset(e,0,sizeof *e);return unavailable(g,"C23 compute: buffer prefix exceeds actual device range");}}
    if(resources>limits->maxPerStageResources||counts[6]>limits->maxPerStageDescriptorUniformBuffers||counts[7]>limits->maxPerStageDescriptorStorageBuffers||counts[0]+counts[1]>limits->maxPerStageDescriptorSamplers||counts[1]+counts[2]+counts[4]>limits->maxPerStageDescriptorSampledImages||counts[3]+counts[5]>limits->maxPerStageDescriptorStorageImages||counts[6]>limits->maxDescriptorSetUniformBuffers||counts[7]>limits->maxDescriptorSetStorageBuffers||counts[0]+counts[1]>limits->maxDescriptorSetSamplers||counts[1]+counts[2]+counts[4]>limits->maxDescriptorSetSampledImages||counts[3]+counts[5]>limits->maxDescriptorSetStorageImages){memset(e,0,sizeof *e);return unavailable(g,"C23 compute: actual descriptor resource limit exceeded");}
    VkResult vk=VK_SUCCESS;
    for(uint32_t set=0;set<SET_LIMIT;++set){VkDescriptorSetLayoutBinding native[BINDING_LIMIT];uint32_t n=0;for(uint32_t i=0;i<bindings;++i)if(e->bindings[i].set==set){native[n++]=(VkDescriptorSetLayoutBinding){e->bindings[i].binding,e->bindings[i].type,e->bindings[i].count,e->bindings[i].stages,NULL};}
        VkDescriptorSetLayoutCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;info.bindingCount=n;info.pBindings=n?native:NULL;vk=g->create_set(g->env.device,&info,NULL,&e->receipt.descriptor_layouts[set]);if(e->receipt.descriptor_layouts[set])++g->stats.descriptor_layouts_created;if(vk!=VK_SUCCESS||!e->receipt.descriptor_layouts[set])goto compute_failed;}
    VkPipelineLayoutCreateInfo layout={0};layout.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;layout.setLayoutCount=SET_LIMIT;layout.pSetLayouts=e->receipt.descriptor_layouts;
    vk=g->create_layout(g->env.device,&layout,NULL,&e->receipt.layout);if(e->receipt.layout)++g->stats.pipeline_layouts_created;if(vk!=VK_SUCCESS||!e->receipt.layout)goto compute_failed;
    VkComputePipelineCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;info.stage=*stage;info.layout=e->receipt.layout;
    vk=g->create_compute(g->env.device,g->cache,1,&info,NULL,&e->receipt.pipeline);if(e->receipt.pipeline)++g->stats.native_pipeline_handles_created;if(vk!=VK_SUCCESS||!e->receipt.pipeline)goto compute_failed;
    e->used=1;e->receipt.cache_key=key_fingerprint(&key);e->receipt.program=program;e->receipt.validation_only=1;e->receipt.draw_ready=0;e->receipt.bind_point=VK_PIPELINE_BIND_POINT_COMPUTE;e->receipt.descriptor_set_count=SET_LIMIT;e->receipt.bindings=e->bindings;e->receipt.binding_count=bindings;
    e->receipt.sampled_images=e->images;e->receipt.sampled_image_count=e->image_count;
    ++g->stats.created;++g->stats.compute_created;++g->stats.live;*out=e->receipt;return FGO_OK;
compute_failed:{char message[128];snprintf(message,sizeof message,"C23 native compute pipeline creation failed: VkResult %d",vk);fgo_log(g->env.diagnostics,2,message);++g->stats.failed;destroy_entry(g,e);return FGO_DRIVER_ERROR;}
}
fgo_status fgo_vk_guest_pipelines_forget(fgo_vk_guest_pipelines *g,uint32_t program){if(!g||!program||!g->env.owner_thread(g->env.user))return FGO_INVALID;fgo_status status=idle(g);if(status)return status;for(uint32_t i=0;i<PIPELINE_LIMIT;++i)if(g->entries[i].used&&g->entries[i].key.program==program)destroy_entry(g,&g->entries[i]);return FGO_OK;}
fgo_status fgo_vk_guest_pipelines_stats(fgo_vk_guest_pipelines *g,fgo_vk_guest_pipeline_stats *out){if(!g||!out||!g->env.owner_thread(g->env.user))return FGO_INVALID;*out=g->stats;return FGO_OK;}
fgo_status fgo_vk_guest_pipelines_close_report(fgo_vk_guest_pipelines *g,fgo_vk_guest_pipeline_stats *report){if(!g||!g->env.owner_thread(g->env.user))return FGO_INVALID;fgo_status status=idle(g);if(status){if(report)*report=g->stats;return status;}for(uint32_t i=0;i<PIPELINE_LIMIT;++i)if(g->entries[i].used)destroy_entry(g,&g->entries[i]);g->destroy_cache(g->env.device,g->cache,NULL);++g->stats.caches_released;if(report)*report=g->stats;free(g->entries);free(g);return FGO_OK;}
fgo_status fgo_vk_guest_pipelines_close(fgo_vk_guest_pipelines *g){return fgo_vk_guest_pipelines_close_report(g,NULL);}
