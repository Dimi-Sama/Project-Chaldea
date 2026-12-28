/* Runtime translation of actually submitted guest GLSL. All guest text, SPIR-V
   and compiler diagnostics remain private build artifacts. No canned shader. */
#include "guest_vk_shaders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <errno.h>
#include <limits.h>
#include <ctype.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef FGO_GUEST_SHADER_SCRIPT
#error Configure the owned translator path
#endif
#ifndef FGO_GLSLANG_RUNTIME
#error Configure the pinned project-local compiler path
#endif
#define MAX_SHADERS 4096
#define MAX_PROGRAMS 2048
typedef struct {uint32_t id,stage,compiled,deleted,references;char *source;size_t bytes;VkShaderModule module;char layout[2304];} shader;
enum {LOOSE_RECORDS=1024,LOOSE_BYTES=16777216};
typedef struct {
 int32_t location;uint32_t span,offset,bytes,set,binding,kind,scalar_bytes,components,columns,rows,elements,array_stride,matrix_stride,row_major;
 char name[128];
} loose_record;
/* Active sampler/image uniforms: GL gives them a location too. No value is
   stored for them here; an update through such a location fails explicitly. */
enum {OPAQUE_UNIFORMS=48};
typedef struct {int32_t location;uint32_t span;char name[64];} opaque_uniform;
typedef struct {uint32_t set,binding,size,count,capacity,native_size,native_descriptor;loose_record *records;uint8_t *data;uint64_t revision;uint32_t opaque_count;opaque_uniform opaque[OPAQUE_UNIFORMS];} loose_stage;
typedef struct {uint32_t id,prepared,linked,validated,count;shader *stages[6],*variants[6],*draw_variants[6];loose_stage uniforms[6];} program;
struct fgo_vk_guest_shaders {fgo_vk_guest_environment env;shader shaders[MAX_SHADERS];program programs[MAX_PROGRAMS];uint32_t nshaders,nprograms,next_name,draw_clip_depth;const char *link_producer;char output[2048];fgo_vk_guest_shader_stats stats;PFN_vkCreateShaderModule create;PFN_vkDestroyShaderModule destroy;};
/* GL shader/program objects share a namespace; opaque guest names must never
   alias another live object kind. Storage slots are stable and separate. */
static shader *find_shader(fgo_vk_guest_shaders *g,uint32_t id){if(id)for(uint32_t i=0;i<g->nshaders;++i)if(g->shaders[i].id==id)return &g->shaders[i];return NULL;}
static program *find_program(fgo_vk_guest_shaders *g,uint32_t id){if(id)for(uint32_t i=0;i<g->nprograms;++i)if(g->programs[i].id==id)return &g->programs[i];return NULL;}
static const char *stage_name(uint32_t type){switch(type){case 0x8b31:return "vert";case 0x8b30:return "frag";case 0x91b9:return "comp";case 0x8dd9:return "geom";case 0x8e88:return "tesc";case 0x8e87:return "tese";default:return NULL;}}
static VkShaderStageFlagBits stage_flag(uint32_t type){switch(type){case 0x8b31:return VK_SHADER_STAGE_VERTEX_BIT;case 0x8b30:return VK_SHADER_STAGE_FRAGMENT_BIT;case 0x91b9:return VK_SHADER_STAGE_COMPUTE_BIT;case 0x8dd9:return VK_SHADER_STAGE_GEOMETRY_BIT;case 0x8e88:return VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;case 0x8e87:return VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;default:return 0;}}
static uint32_t stage_binding(uint32_t type){switch(type){case 0x8b31:return 0;case 0x8b30:return 1;case 0x91b9:return 2;case 0x8dd9:return 3;case 0x8e88:return 4;case 0x8e87:return 5;default:return UINT32_MAX;}}
static int shader_owner(fgo_vk_guest_shaders *g){return g&&g->env.owner_thread&&g->env.owner_thread(g->env.user);}
static void free_loose(loose_stage *s){free(s->records);free(s->data);memset(s,0,sizeof *s);}
static int unsigned_field(const char *text,uint32_t *out){
 if(!*text)return 0;uint64_t value=0;for(const unsigned char *p=(const unsigned char*)text;*p;p++){
  if(*p<'0'||*p>'9')return 0;value=value*10+(*p-'0');if(value>UINT32_MAX)return 0;
 }*out=(uint32_t)value;return 1;
}
static int location_field(const char *text,int32_t *out){uint32_t value;if(!strcmp(text,"-1")){*out=-1;return 1;}if(!unsigned_field(text,&value)||value>INT32_MAX)return 0;*out=(int32_t)value;return 1;}
static uint32_t scalar_kind(const char *text){return !strcmp(text,"float")?1:!strcmp(text,"int")?2:!strcmp(text,"uint")?3:!strcmp(text,"bool")?4:0;}
static int same_shape(const loose_record *a,const loose_record *b){return a->kind==b->kind&&a->scalar_bytes==b->scalar_bytes&&a->components==b->components&&a->columns==b->columns&&a->rows==b->rows&&a->elements==b->elements;}
static int location_overlap(const loose_record *a,const loose_record *b){return a->location>=0&&b->location>=0&&(uint64_t)a->location<(uint64_t)b->location+b->span&&(uint64_t)b->location<(uint64_t)a->location+a->span;}
static fgo_status read_loose(fgo_vk_guest_shaders *g,shader *shader_out,loose_stage *out){
 FILE *file=fopen(shader_out->layout,"rb");if(!file)return FGO_IO_ERROR;
 char line[2048];uint32_t lines=0,header=0,ready=0,stage=0,block=0,host_token=0,host_preflight=0,native_descriptor_bytes=0,workgroup_seen=0,clip_seen=0,draw_id_seen=0,original_token_seen=0;fgo_status status=FGO_OK;
 struct {uint32_t set,binding,count;} seen[160];uint32_t nseen=0;
 while(fgets(line,sizeof line,file)){
  if(++lines>4096||!strchr(line,'\n')){status=FGO_INVALID;break;}
  size_t end=strcspn(line,"\r\n");line[end]=0;char *fields[20];uint32_t n=1;fields[0]=line;
  for(char *p=line;*p;p++)if(*p=='\t'){*p=0;if(n==20){status=FGO_INVALID;break;}fields[n++]=p+1;}
  if(status)break;
  if(!strcmp(fields[0],"FGO_SHADER_LAYOUT")){if(header++||lines!=1||n!=2||strcmp(fields[1],"1")){status=FGO_INVALID;break;}}
  else if(!strcmp(fields[0],"READY")){if(ready++||n!=3||strcmp(fields[1],"1")||strcmp(fields[2],"1")){status=FGO_UNAVAILABLE;break;}}
  else if(!strcmp(fields[0],"STAGE")){if(stage++||n!=2||strcmp(fields[1],stage_name(shader_out->stage))){status=FGO_INVALID;break;}}
  else if(!strcmp(fields[0],"VERTEX_CLIP_DEPTH")){
   if(clip_seen++||n!=4||shader_out->stage!=0x8b31||strcmp(fields[1],"1")||strcmp(fields[2],"37726")||strcmp(fields[3],"37727")){status=FGO_INVALID;break;}
  }
  else if(!strcmp(fields[0],"DRAW_ID_ABI")){
   if(draw_id_seen++||n!=3||shader_out->stage!=0x8b31||strcmp(fields[1],"1")||strcmp(fields[2],"4426")){status=FGO_INVALID;break;}
   if(!g->env.enabled_features11.shaderDrawParameters){status=FGO_UNAVAILABLE;break;}
  }
  else if(!strcmp(fields[0],"ORIGINAL_UBO_TOKEN")){
   const char *expected[]={"1","1","96","8","112","0","1","2","97","0"};
   if(original_token_seen++||n!=11||shader_out->stage!=0x8b31){status=FGO_INVALID;break;}
   for(uint32_t k=0;k<10;++k)if(strcmp(fields[k+1],expected[k])){status=FGO_INVALID;break;}
   if(status)break;/* No loose uniform is allocated for the independent original UBO token. */
  }
  else if(!strcmp(fields[0],"WORKGROUP_MEMORY")){
   /* This is native compute allocation metadata, never loose-uniform storage.
      The pipeline consumes the same immutable reflected allocation receipt. */
   uint32_t bytes=0;
   if(workgroup_seen++||n!=3||shader_out->stage!=0x91b9||strcmp(fields[1],"1")||!unsigned_field(fields[2],&bytes)){status=FGO_INVALID;break;}
   if(bytes>g->env.properties.limits.maxComputeSharedMemorySize){status=FGO_UNAVAILABLE;break;}
  }
  else if(!strcmp(fields[0],"BLOCK")){
   if(block++||n!=4||!unsigned_field(fields[1],&out->set)||!unsigned_field(fields[2],&out->binding)||!unsigned_field(fields[3],&out->size)||
      out->set!=3||out->binding!=stage_binding(shader_out->stage)||out->size>LOOSE_BYTES||out->size>g->env.properties.limits.maxUniformBufferRange){status=FGO_UNAVAILABLE;break;}
   out->native_size=out->size;
  }else if(!strcmp(fields[0],"HOST_TOKEN_STORAGE")){
   /* The compiler proved the original location0 vec4[1] declaration and its
      complete64bit consumer before removing a now-unused native UBO. */
   if(host_token++||!block||(shader_out->stage!=0x8b30&&shader_out->stage!=0x8b31)||out->native_size||out->count||n!=10||
      strcmp(fields[1],"1")||strcmp(fields[2],"0")||strcmp(fields[3],"1")||strcmp(fields[4],"16")||strcmp(fields[5],"16")||
      strcmp(fields[6],"float")||strcmp(fields[7],"4")||strcmp(fields[8],"4")||strcmp(fields[9],"g_constants")){status=FGO_UNAVAILABLE;break;}
   out->records=calloc(1,sizeof *out->records);if(!out->records){status=FGO_UNAVAILABLE;break;}
   out->capacity=out->count=1;out->size=16;loose_record *r=out->records;
   r->location=0;r->span=r->elements=1;r->bytes=r->array_stride=16;r->set=out->set;r->binding=out->binding;
   r->kind=1;r->scalar_bytes=r->components=r->rows=4;r->columns=1;memcpy(r->name,"g_constants",12);
  }else if(!strcmp(fields[0],"TEXTURE64_PREFLIGHT")){
   if(n<2){status=FGO_INVALID;break;}
   if(!strcmp(fields[1],"2")){
    const char *expected[]={"2","0","0","0","8","16","4294967295","4294967295","2","96","0"};
    if(host_preflight++||n!=12){status=FGO_UNAVAILABLE;break;}
    for(uint32_t i=0;i<11;i++)if(strcmp(fields[i+1],expected[i])){status=FGO_UNAVAILABLE;break;}
    if(status)break;
   }else if(strcmp(fields[1],"1")){status=FGO_UNAVAILABLE;break;}
  }else if(!strcmp(fields[0],"DESCRIPTOR")){
   uint32_t set,binding,type,count,bytes;
   if(n!=7||!unsigned_field(fields[1],&set)||!unsigned_field(fields[2],&binding)||!unsigned_field(fields[3],&type)||!unsigned_field(fields[4],&count)||!unsigned_field(fields[5],&bytes)){status=FGO_INVALID;break;}
   if(nseen<160){seen[nseen].set=set;seen[nseen].binding=binding;seen[nseen++].count=count;}
   if(set==3&&binding==stage_binding(shader_out->stage)){
    if(out->native_descriptor||type!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||count!=1){status=FGO_UNAVAILABLE;break;}
    out->native_descriptor=1;native_descriptor_bytes=bytes;
   }
  }else if(!strcmp(fields[0],"LOOSE")){
   loose_record r={0};if(!block||host_token||n!=17||!location_field(fields[1],&r.location)){status=FGO_INVALID;break;}
   uint32_t *values[]={&r.span,&r.offset,&r.bytes,&r.set,&r.binding,&r.scalar_bytes,&r.components,&r.columns,&r.rows,&r.elements,&r.array_stride,&r.matrix_stride,&r.row_major};
   const uint32_t slots[]={2,3,4,5,6,8,9,10,11,12,13,14,15};
   for(uint32_t i=0;i<13;i++)if(!unsigned_field(fields[slots[i]],values[i])){status=FGO_INVALID;break;}
   r.kind=scalar_kind(fields[7]);size_t length=strlen(fields[16]);
   if(status||!r.kind||!length||length>=sizeof r.name||(!isalpha((unsigned char)fields[16][0])&&fields[16][0]!='_')){status=FGO_INVALID;break;}
   for(size_t i=0;i<length;i++)if(!isalnum((unsigned char)fields[16][i])&&fields[16][i]!='_')status=FGO_INVALID;
   if(status)break;memcpy(r.name,fields[16],length+1);
   if(!r.span||r.span!=r.elements||r.set!=out->set||r.binding!=out->binding||!r.bytes||r.offset>out->size||r.bytes>out->size-r.offset||
      !r.columns||r.columns>4||!r.rows||r.rows>4||r.components!=r.columns*r.rows||
      (r.scalar_bytes!=1&&r.scalar_bytes!=2&&r.scalar_bytes!=4&&r.scalar_bytes!=8)||r.row_major>1||
      (r.location>=0&&(uint64_t)r.location+r.span>UINT64_C(2147483648))){status=FGO_INVALID;break;}
   uint64_t element=(uint64_t)r.scalar_bytes*r.components;
   if(r.columns>1){uint32_t vectors=r.row_major?r.rows:r.columns;uint32_t lanes=r.row_major?r.columns:r.rows;
    if(!r.matrix_stride||r.matrix_stride<(uint64_t)lanes*r.scalar_bytes){status=FGO_INVALID;break;}element=(uint64_t)r.matrix_stride*vectors;
   }else if(r.matrix_stride){status=FGO_INVALID;break;}
   if((r.array_stride&&(r.array_stride<element||r.bytes!=(uint64_t)r.array_stride*r.elements))||
      (!r.array_stride&&(r.elements!=1||r.bytes!=element))){status=FGO_INVALID;break;}
   for(uint32_t i=0;i<out->count;i++){loose_record *other=&out->records[i];if(location_overlap(&r,other)||
      (r.offset<other->offset+other->bytes&&other->offset<r.offset+r.bytes)){status=FGO_INVALID;break;}}
   if(status)break;if(out->count==LOOSE_RECORDS){status=FGO_UNAVAILABLE;break;}
   if(out->count==out->capacity){uint32_t cap=out->capacity?out->capacity*2:16;loose_record *records=realloc(out->records,cap*sizeof *records);if(!records){status=FGO_UNAVAILABLE;break;}out->records=records;out->capacity=cap;}
   out->records[out->count++]=r;
  }else if(!strcmp(fields[0],"RESOURCE_MAPPING")){
   /* domain, GL binding, set, binding, active, name. An active sampler or
      image uniform is recorded by name so that link can give it a location. */
   uint32_t set,binding,active;
   if(n!=7||!unsigned_field(fields[3],&set)||!unsigned_field(fields[4],&binding)||!unsigned_field(fields[5],&active)){status=FGO_INVALID;break;}
   if(active&&(!strcmp(fields[1],"SAMPLED")||!strcmp(fields[1],"IMAGE"))){
    size_t length=strlen(fields[6]);uint32_t span=1;
    for(uint32_t i=0;i<nseen;i++)if(seen[i].set==set&&seen[i].binding==binding)span=seen[i].count;
    if(!length||length>=sizeof out->opaque[0].name||out->opaque_count==OPAQUE_UNIFORMS){status=FGO_UNAVAILABLE;break;}
    opaque_uniform *o=&out->opaque[out->opaque_count++];o->location=-1;o->span=span;memcpy(o->name,fields[6],length+1);
   }
  }else if(strcmp(fields[0],"FEATURE")&&strcmp(fields[0],"STORAGE_RUNTIME")&&strcmp(fields[0],"SAMPLED_IMAGE")&&strcmp(fields[0],"LOCAL_SIZE")&&strcmp(fields[0],"IO")&&strcmp(fields[0],"HANDLE_TABLE")){status=FGO_UNAVAILABLE;break;}
 }
 int io=ferror(file);if(fclose(file))io=1;if(io)status=FGO_IO_ERROR;
 if(!status&&(!header||!ready||!stage||!block))status=FGO_INVALID;
 if(!status&&(host_token!=host_preflight||(host_token&&out->native_descriptor)||
    (out->native_size&&(!out->native_descriptor||!native_descriptor_bytes||native_descriptor_bytes>out->native_size))||
    (!out->native_size&&out->native_descriptor)))status=FGO_UNAVAILABLE;
 if(!status&&out->size){out->data=calloc(1,out->size);if(!out->data)status=FGO_UNAVAILABLE;}
 if(status)free_loose(out);return status;
}
static void release_shader(fgo_vk_guest_shaders *g,shader *s){if(s->module){g->destroy(g->env.device,s->module,NULL);s->module=VK_NULL_HANDLE;--g->stats.modules_live;++g->stats.modules_destroyed;}free(s->source);s->source=NULL;s->bytes=0;s->id=0;++g->stats.deleted;}
static fgo_status compile(fgo_vk_guest_shaders *g,shader *s){
 if(!s->source||s->module)return FGO_UNAVAILABLE;const char *stage=stage_name(s->stage);if(!stage)return FGO_UNAVAILABLE;
 char input[2304],output[2304],metadata[2304];snprintf(input,sizeof input,"%s/shader-%u.%s.glsl",g->output,s->id,stage);snprintf(output,sizeof output,"%s/shader-%u.%s.spv",g->output,s->id,stage);snprintf(metadata,sizeof metadata,"%s/shader-%u.%s.json",g->output,s->id,stage);
 FILE *f=fopen(input,"wb");if(!f)return FGO_IO_ERROR;size_t written=fwrite(s->source,1,s->bytes,f);int closed=fclose(f);if(written!=s->bytes||closed)return FGO_IO_ERROR;
 char features[512]="";
 if(g->env.enabled_features.shaderInt64)strcat(features,"shaderInt64,");
 if(g->env.enabled_features12.bufferDeviceAddress)strcat(features,"bufferDeviceAddress,");
 if(g->env.enabled_features.vertexPipelineStoresAndAtomics)strcat(features,"vertexPipelineStoresAndAtomics,");
 if(g->env.enabled_features.shaderStorageImageWriteWithoutFormat)strcat(features,"shaderStorageImageWriteWithoutFormat,");
 if(g->env.enabled_features.shaderStorageImageExtendedFormats)strcat(features,"shaderStorageImageExtendedFormats,");
 if(g->env.enabled_features.shaderImageGatherExtended)strcat(features,"shaderImageGatherExtended,");
 if(g->env.enabled_features12.scalarBlockLayout)strcat(features,"scalarBlockLayout,");
 if(g->env.enabled_features11.shaderDrawParameters)strcat(features,"shaderDrawParameters,");
 if(g->env.enabled_features.shaderClipDistance)strcat(features,"shaderClipDistance,");
 if(g->env.enabled_features.tessellationShader)strcat(features,"tessellationShader,");
 if(g->env.enabled_features.shaderSampledImageArrayDynamicIndexing)strcat(features,"shaderSampledImageArrayDynamicIndexing,");
 if(g->env.enabled_features12.shaderSampledImageArrayNonUniformIndexing)strcat(features,"shaderSampledImageArrayNonUniformIndexing,");
 if(*features)features[strlen(features)-1]=0;
 char extra[2400]="";if(g->link_producer)snprintf(extra,sizeof extra," --link-producer \"%s\"",g->link_producer);
 if(g->draw_clip_depth){if(g->link_producer||g->draw_clip_depth!=0x935e||s->stage!=0x8b31)return FGO_INVALID;snprintf(extra,sizeof extra," --draw-clip-depth 0x935e");}
 char command[16384];int length=snprintf(command,sizeof command,"\"%s\" \"%s\" --input \"%s\" --stage %s --output \"%s\" --metadata \"%s\" --glslang \"%s\" --features \"%s\"%s",FGO_PYTHON,FGO_GUEST_SHADER_SCRIPT,input,stage,output,metadata,FGO_GLSLANG_RUNTIME,features,extra);
 if(length<=0||(size_t)length>=sizeof command)return FGO_INVALID;wchar_t wide[16384];if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,command,-1,wide,16384))return FGO_INVALID;
 STARTUPINFOW start={0};start.cb=sizeof start;PROCESS_INFORMATION child={0};
 if(!CreateProcessW(NULL,wide,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&start,&child)){char message[128];snprintf(message,sizeof message,"C23 approved shader compiler process unavailable: Win32 error %lu",GetLastError());fgo_log(g->env.diagnostics,2,message);return FGO_UNAVAILABLE;}
 DWORD wait=WaitForSingleObject(child.hProcess,60000),exit=UINT32_MAX;
 if(wait==WAIT_OBJECT_0)GetExitCodeProcess(child.hProcess,&exit);
 /* A compiler timeout is retained until actual process exit; never kill a
    process or reuse its output while it still owns the artifact files. */
 if(wait!=WAIT_OBJECT_0){WaitForSingleObject(child.hProcess,INFINITE);GetExitCodeProcess(child.hProcess,&exit);}
 CloseHandle(child.hThread);CloseHandle(child.hProcess);
 if(exit){++g->stats.failed;char message[256];snprintf(message,sizeof message,"C23 shader %u (%s) translation/compile rejected; private metadata retained",s->id,stage);fgo_log(g->env.diagnostics,2,message);return FGO_UNAVAILABLE;}
 f=fopen(output,"rb");if(!f)return FGO_IO_ERROR;if(fseek(f,0,SEEK_END)){fclose(f);return FGO_IO_ERROR;}long bytes=ftell(f);rewind(f);if(bytes<20||bytes%4||bytes>16777216){fclose(f);return FGO_INVALID;}
 uint32_t *code=malloc((size_t)bytes);if(!code){fclose(f);return FGO_UNAVAILABLE;}size_t read=fread(code,1,(size_t)bytes,f);closed=fclose(f);if(read!=(size_t)bytes||closed||code[0]!=0x07230203){free(code);return FGO_IO_ERROR;}
 VkShaderModuleCreateInfo info={0};info.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;info.codeSize=(size_t)bytes;info.pCode=code;VkResult status=g->create(g->env.device,&info,NULL,&s->module);free(code);
 if(status!=VK_SUCCESS||!s->module){if(s->module){g->destroy(g->env.device,s->module,NULL);s->module=VK_NULL_HANDLE;}++g->stats.failed;return FGO_DRIVER_ERROR;}snprintf(s->layout,sizeof s->layout,"%s/shader-%u.%s.layout.tsv",g->output,s->id,stage);s->compiled=1;++g->stats.compiled;++g->stats.translated;++g->stats.modules_live;return FGO_OK;
}
fgo_status fgo_vk_guest_shaders_open(const fgo_vk_guest_environment *env,const char *output,fgo_vk_guest_shaders **out){
 if(!env||!output||!out||!env->owner_thread(env->user))return FGO_INVALID;*out=NULL;fgo_vk_guest_shaders *g=calloc(1,sizeof *g);if(!g)return FGO_UNAVAILABLE;g->env=*env;
 int n=snprintf(g->output,sizeof g->output,"%s/vulkan-shaders",output);if(n<=0||(size_t)n>=sizeof g->output){free(g);return FGO_INVALID;}
 if(_mkdir(g->output)&&errno!=EEXIST){free(g);return FGO_IO_ERROR;}
 g->create=(PFN_vkCreateShaderModule)env->get_device_proc(env->device,"vkCreateShaderModule");g->destroy=(PFN_vkDestroyShaderModule)env->get_device_proc(env->device,"vkDestroyShaderModule");if(!g->create||!g->destroy){free(g);return FGO_UNAVAILABLE;}*out=g;return FGO_OK;
}
static int32_t uniform_location(const program *p,const char *text);
fgo_status fgo_vk_guest_shaders_call(fgo_vk_guest_shaders *g,const char *name,const fgo_stream_args *a,uint64_t *result,uint32_t *handled){
 if(!g||!name||!a||!result||!handled||!g->env.owner_thread(g->env.user))return FGO_INVALID;*handled=1;*result=0;uint32_t id=(uint32_t)a->i[0];shader *s=find_shader(g,id);program *p=find_program(g,id);
 if(!strcmp(name,"glCreateShader")){if(!stage_name(id)||g->nshaders==MAX_SHADERS)return FGO_UNAVAILABLE;s=&g->shaders[g->nshaders++];s->id=++g->next_name;s->stage=id;*result=s->id;}
 else if(!strcmp(name,"glShaderSource")){if(!s||s->compiled||s->deleted||!a->i[2]||(uint32_t)a->i[1]!=1)return FGO_UNAVAILABLE;const char *text=*(const char **)(uintptr_t)a->i[2];if(!text)return FGO_INVALID;int32_t given=a->i[3]?*(const int32_t *)(uintptr_t)a->i[3]:-1;size_t bytes=given>=0?(size_t)given:strlen(text);if(bytes>1048576)return FGO_UNAVAILABLE;char *copy=malloc(bytes+1);if(!copy)return FGO_UNAVAILABLE;memcpy(copy,text,bytes);copy[bytes]=0;free(s->source);s->source=copy;s->bytes=bytes;}
 else if(!strcmp(name,"glCompileShader")){if(!s)return FGO_INVALID;++g->stats.submitted;return compile(g,s);}
 else if(!strcmp(name,"glGetShaderiv")){if(!s||!a->i[2])return FGO_INVALID;int32_t value;if((uint32_t)a->i[1]==0x8b81)value=(int32_t)s->compiled;else if((uint32_t)a->i[1]==0x8b84)value=1;else if((uint32_t)a->i[1]==0x8b4f)value=(int32_t)s->stage;else return FGO_UNAVAILABLE;memcpy((void *)(uintptr_t)a->i[2],&value,4);}
 else if(!strcmp(name,"glGetShaderInfoLog")||!strcmp(name,"glGetProgramInfoLog")){if((!strcmp(name,"glGetShaderInfoLog")&&!s)||(!strcmp(name,"glGetProgramInfoLog")&&!p)||(int32_t)a->i[1]<0)return FGO_INVALID;if((uint32_t)a->i[1]&&a->i[3])*(char *)(uintptr_t)a->i[3]=0;if(a->i[2])*(int32_t *)(uintptr_t)a->i[2]=0;}
 else if(!strcmp(name,"glDeleteShader")){if(!s)return FGO_INVALID;s->deleted=1;if(!s->references)release_shader(g,s);}
 else if(!strcmp(name,"glCreateProgram")){if(g->nprograms==MAX_PROGRAMS)return FGO_UNAVAILABLE;p=&g->programs[g->nprograms++];p->id=++g->next_name;*result=p->id;++g->stats.programs;}
 else if(!strcmp(name,"glAttachShader")){s=find_shader(g,(uint32_t)a->i[1]);if(!p||p->linked||!s||s->deleted||!s->compiled||p->count==6)return FGO_UNAVAILABLE;for(uint32_t i=0;i<p->count;++i)if(p->stages[i]->stage==s->stage)return FGO_UNAVAILABLE;p->stages[p->count++]=s;++s->references;}
 else if(!strcmp(name,"glLinkProgram")){if(!p||!p->count||p->prepared)return FGO_UNAVAILABLE;/* Native interface/pipeline validation must commit the link. */p->prepared=1;}
 else if(!strcmp(name,"glGetProgramiv")){if(!p||!a->i[2])return FGO_INVALID;int32_t value;if((uint32_t)a->i[1]==0x8b82)value=(int32_t)p->linked;else if((uint32_t)a->i[1]==0x8b83)value=(int32_t)p->validated;else if((uint32_t)a->i[1]==0x8b84)value=1;else return FGO_UNAVAILABLE;memcpy((void *)(uintptr_t)a->i[2],&value,4);}
 else if(!strcmp(name,"glGetUniformLocation")){
  /* GLint result; -1 for a name that is not an active uniform of a linked
     program. The name is a bounded NUL-terminated string of the image. */
  const char *text=(const char *)(uintptr_t)a->i[1];if(!p||!text)return FGO_INVALID;
  if(!memchr(text,0,256))return FGO_INVALID;
  int32_t location=p->linked?uniform_location(p,text):-1;*result=(uint64_t)(uint32_t)location;
 }
 else if(!strcmp(name,"glDeleteProgram")){if(!p)return FGO_INVALID;for(uint32_t i=0;i<p->count;++i)free_loose(&p->uniforms[i]);for(uint32_t i=0;i<p->count;++i){if(p->variants[i]){release_shader(g,p->variants[i]);free(p->variants[i]);}if(p->draw_variants[i]){release_shader(g,p->draw_variants[i]);free(p->draw_variants[i]);}}for(uint32_t i=0;i<p->count;++i){s=p->stages[i];if(!s->references)return FGO_INVALID;--s->references;if(s->deleted&&!s->references)release_shader(g,s);}memset(p,0,sizeof *p);}
 else {*handled=0;}
 return FGO_OK;
}
fgo_status fgo_vk_guest_shaders_stats(fgo_vk_guest_shaders *g,fgo_vk_guest_shader_stats *out){if(!g||!out)return FGO_INVALID;*out=g->stats;return FGO_OK;}
fgo_status fgo_vk_guest_shaders_layouts(fgo_vk_guest_shaders *g,uint32_t id,const char **out,uint32_t capacity,uint32_t *count){program *p=g?find_program(g,id):NULL;if(!p||!p->prepared||!out||!count||capacity<p->count)return FGO_INVALID;*count=p->count;for(uint32_t i=0;i<p->count;++i)out[i]=(p->variants[i]?p->variants[i]:p->stages[i])->layout;return FGO_OK;}
typedef struct {unsigned storage,location,span,bytes,components,flat,linear;char kind[16],name[128];} link_io;
static int single_interface(const char *path,unsigned storage,link_io *out){
 FILE *f=fopen(path,"rb");if(!f)return 0;char line[2048];unsigned count=0,lines=0;
 while(fgets(line,sizeof line,f)){if(++lines>1024){count=0;break;}link_io io={0};
  if(sscanf(line,"IO\t%u\t%u\t%u\t%15s\t%u\t%u\t%u\t%u\t%127s",&io.storage,&io.location,&io.span,io.kind,&io.bytes,&io.components,&io.flat,&io.linear,io.name)==9&&io.storage==storage){*out=io;++count;}
 }
 int bad=ferror(f);if(fclose(f))bad=1;return !bad&&count==1;
}
fgo_status fgo_vk_guest_shaders_prepare_link(fgo_vk_guest_shaders *g,uint32_t id){
 program *p=g?find_program(g,id):NULL;if(!p||!p->prepared||!g->env.owner_thread(g->env.user))return FGO_INVALID;
 if(p->count!=2)return FGO_OK;unsigned vi=2,fi=2;for(unsigned i=0;i<2;++i){if(p->stages[i]->stage==0x8b31)vi=i;else if(p->stages[i]->stage==0x8b30)fi=i;}
 if(vi==2||fi==2||p->variants[fi])return FGO_OK;
 link_io v={0},f={0};if(!single_interface(p->stages[vi]->layout,3,&v)||!single_interface(p->stages[fi]->layout,1,&f))return FGO_OK;
 const char *vm=strrchr(v.name,'.'),*fm=strrchr(f.name,'.');
 if(!vm||!fm||strcmp(vm,fm)||v.location!=f.location||v.span!=1||f.span!=1||v.bytes!=4||f.bytes!=4||strcmp(v.kind,"float")||strcmp(f.kind,"float")||v.components!=2||f.components!=4||v.flat||f.flat||v.linear||f.linear)return FGO_OK;
 /* This selects a proof attempt only. The compiler rechecks hashed producer
    reflection, exact block/member and every consumer use before accepting. */
 shader *original=p->stages[fi],*variant=calloc(1,sizeof *variant);if(!variant)return FGO_UNAVAILABLE;
 char saved[2048],producer[2304];snprintf(saved,sizeof saved,"%s",g->output);
 size_t length=strlen(p->stages[vi]->layout);if(length<11){free(variant);return FGO_INVALID;}
 snprintf(producer,sizeof producer,"%.*s.json",(int)(length-11),p->stages[vi]->layout);
 int n=snprintf(g->output,sizeof g->output,"%s/program-%u",saved,id);if(n<=0||(size_t)n>=sizeof g->output){snprintf(g->output,sizeof g->output,"%s",saved);free(variant);return FGO_INVALID;}
 if(_mkdir(g->output)&&errno!=EEXIST){snprintf(g->output,sizeof g->output,"%s",saved);free(variant);return FGO_IO_ERROR;}
 variant->id=original->id;variant->stage=original->stage;variant->source=original->source;variant->bytes=original->bytes;
 g->link_producer=producer;fgo_status status=compile(g,variant);g->link_producer=NULL;snprintf(g->output,sizeof g->output,"%s",saved);
 variant->source=NULL;variant->bytes=0; /* Source is borrowed, never stolen. */
 if(status){free(variant);return status;}p->variants[fi]=variant;return FGO_OK;
}
/* Uniforms declared without a location receive one at link, as in GL, and
   the image asks for it by name. The numbering is this executor's own: after
   every declared location, in stage and declaration order, one range per name
   shared by all stages. The image only ever passes the value back. */
static fgo_status assign_locations(program *p,loose_stage *pending){
 uint64_t next=0;
 for(uint32_t i=0;i<p->count;i++)for(uint32_t n=0;n<pending[i].count;n++){const loose_record *r=&pending[i].records[n];
  if(r->location>=0&&(uint64_t)r->location+r->span>next)next=(uint64_t)r->location+r->span;}
 for(uint32_t i=0;i<p->count;i++)for(uint32_t n=0;n<pending[i].count;n++){loose_record *r=&pending[i].records[n];if(r->location>=0)continue;
  int32_t location=-1;
  for(uint32_t j=0;j<=i&&location<0;j++)for(uint32_t m=0;m<(j==i?n:pending[j].count);m++){const loose_record *o=&pending[j].records[m];
   if(!strcmp(o->name,r->name)){if(!same_shape(o,r)||o->span!=r->span||o->location<0)return FGO_UNAVAILABLE;location=o->location;break;}}
  if(location<0){if(next+r->span>INT32_MAX)return FGO_UNAVAILABLE;location=(int32_t)next;next+=r->span;}
  r->location=location;
 }
 for(uint32_t i=0;i<p->count;i++)for(uint32_t n=0;n<pending[i].opaque_count;n++){opaque_uniform *r=&pending[i].opaque[n];
  int32_t location=-1;
  for(uint32_t j=0;j<=i&&location<0;j++)for(uint32_t m=0;m<(j==i?n:pending[j].opaque_count);m++){const opaque_uniform *o=&pending[j].opaque[m];
   if(!strcmp(o->name,r->name)){if(o->span!=r->span)return FGO_UNAVAILABLE;location=o->location;break;}}
  if(location<0){if(next+r->span>INT32_MAX)return FGO_UNAVAILABLE;location=(int32_t)next;next+=r->span;}
  r->location=location;
 }
 /* One name, one location, in every stage. */
 for(uint32_t i=0;i<p->count;i++)for(uint32_t n=0;n<pending[i].count;n++)for(uint32_t j=i+1;j<p->count;j++)for(uint32_t m=0;m<pending[j].count;m++)
  if(!strcmp(pending[i].records[n].name,pending[j].records[m].name)&&pending[i].records[n].location!=pending[j].records[m].location)return FGO_UNAVAILABLE;
 for(uint32_t i=0;i<p->count;i++)for(uint32_t n=0;n<pending[i].opaque_count;n++)for(uint32_t j=0;j<p->count;j++)for(uint32_t m=0;m<pending[j].count;m++)
  if(!strcmp(pending[i].opaque[n].name,pending[j].records[m].name))return FGO_UNAVAILABLE;
 return FGO_OK;
}
static int32_t uniform_location(const program *p,const char *text){
 char base[128];size_t length=0;while(length<sizeof base&&text[length]&&text[length]!='[')++length;
 if(!length||length==sizeof base)return -1;memcpy(base,text,length);base[length]=0;
 uint64_t element=0;
 if(text[length]=='['){const char *d=text+length+1;uint32_t digits=0;for(;*d>='0'&&*d<='9';++d){element=element*10+(uint64_t)(*d-'0');if(++digits>9)return -1;}if(!digits||d[0]!=']'||d[1])return -1;}
 for(uint32_t i=0;i<p->count;i++){
  for(uint32_t n=0;n<p->uniforms[i].count;n++){const loose_record *r=&p->uniforms[i].records[n];if(r->location>=0&&!strcmp(r->name,base))return element<r->span?(int32_t)(r->location+element):-1;}
  for(uint32_t n=0;n<p->uniforms[i].opaque_count;n++){const opaque_uniform *o=&p->uniforms[i].opaque[n];if(o->location>=0&&!strcmp(o->name,base))return element<o->span?(int32_t)(o->location+element):-1;}
 }
 return -1; /* not an active uniform of this program */
}
fgo_status fgo_vk_guest_shaders_mark_linked(fgo_vk_guest_shaders *g,uint32_t id){
 program *p=g?find_program(g,id):NULL;if(!shader_owner(g)||!p||!p->prepared)return FGO_INVALID;if(p->linked)return FGO_OK;
 loose_stage pending[6]={0};fgo_status status=FGO_OK;
 for(uint32_t i=0;i<p->count&&!status;i++)status=read_loose(g,p->variants[i]?p->variants[i]:p->stages[i],&pending[i]);
 /* One GL location names one consistent value across stages. Native std140
    offsets/strides may differ, but overlapping GL declarations cannot. */
 for(uint32_t i=0;i<p->count&&!status;i++)for(uint32_t j=i+1;j<p->count&&!status;j++)
  for(uint32_t a=0;a<pending[i].count&&!status;a++)for(uint32_t b=0;b<pending[j].count;b++){
   const loose_record *x=&pending[i].records[a],*y=&pending[j].records[b];
   if(location_overlap(x,y)&&(x->location!=y->location||x->span!=y->span||strcmp(x->name,y->name)||!same_shape(x,y))){status=FGO_UNAVAILABLE;break;}
  }
 if(!status)status=assign_locations(p,pending);
 if(status){for(uint32_t i=0;i<6;i++)free_loose(&pending[i]);return status;}
 for(uint32_t i=0;i<p->count;i++)p->uniforms[i]=pending[i];p->linked=1;++g->stats.linked;return FGO_OK;
}
fgo_status fgo_vk_guest_shaders_use_program(fgo_vk_guest_shaders *g,uint32_t id){
 if(!shader_owner(g))return FGO_INVALID;if(!id)return FGO_OK;program *p=find_program(g,id);return p&&p->linked?FGO_OK:FGO_INVALID;
}
fgo_status fgo_vk_guest_shaders_uniforms(fgo_vk_guest_shaders *g,uint32_t id,VkShaderStageFlagBits stage,fgo_vk_guest_uniform_storage *out){
 if(!shader_owner(g)||!out)return FGO_INVALID;program *p=find_program(g,id);if(!p||!p->linked)return FGO_INVALID;
 for(uint32_t i=0;i<p->count;i++)if(stage_flag(p->stages[i]->stage)==stage){const loose_stage *s=&p->uniforms[i];
  *out=(fgo_vk_guest_uniform_storage){stage,s->set,s->binding,1,s->size,s->revision,s->data,s->native_size,s->native_descriptor};return FGO_OK;
 }
 return FGO_INVALID;
}
fgo_status fgo_vk_guest_shaders_uniform_call(fgo_vk_guest_shaders *g,uint32_t id,const char *name,const fgo_stream_args *args,uint64_t *result,uint32_t *handled){
 if(handled)*handled=0;if(!shader_owner(g)||!name||!args||!result||!handled)return FGO_INVALID;
 if(strcmp(name,"glUniform4fv"))return FGO_UNAVAILABLE;*handled=1;program *p=find_program(g,id);if(!p||!p->linked)return FGO_INVALID;
 int32_t location=(int32_t)(uint32_t)args->i[0],count=(int32_t)(uint32_t)args->i[1];
 if(count<0||location< -1)return FGO_INVALID;if(location== -1){*result=0;return FGO_OK;}
 loose_record *matched[6]={0};uint32_t found=0;
 for(uint32_t i=0;i<p->count;i++)for(uint32_t n=0;n<p->uniforms[i].count;n++){
  loose_record *r=&p->uniforms[i].records[n];if(r->location<0||location<r->location||(uint32_t)(location-r->location)>=r->span)continue;
  uint32_t element=(uint32_t)(location-r->location);
  if(r->kind!=1||r->scalar_bytes!=4||r->components!=4||r->columns!=1||r->rows!=4||r->matrix_stride||r->row_major||r->offset%16||r->array_stride%16)return FGO_UNAVAILABLE;
  if((uint32_t)count>r->elements-element)return FGO_INVALID;
  if(count&&p->uniforms[i].revision==UINT64_MAX)return FGO_UNAVAILABLE;
  matched[i]=r;found=1;break;
 }
 if(!found)return FGO_UNAVAILABLE;if(!count){*result=0;return FGO_OK;}if(!args->i[2])return FGO_INVALID;
 size_t bytes=(size_t)(uint32_t)count*16;uint8_t *packed=malloc(bytes);if(!packed)return FGO_UNAVAILABLE;
 /* Snapshot once, including a caller using a borrowed uniform view as input.
    No mutation occurs until every destination stage/type/count was validated. */
 memcpy(packed,(const void*)(uintptr_t)args->i[2],bytes);
 for(uint32_t i=0;i<p->count;i++)if(matched[i]){
  loose_record *r=matched[i];uint32_t first=(uint32_t)(location-r->location),stride=r->array_stride?r->array_stride:16;
  for(uint32_t n=0;n<(uint32_t)count;n++)memcpy(p->uniforms[i].data+r->offset+(first+n)*stride,packed+(size_t)n*16,16);
  ++p->uniforms[i].revision;
 }
 free(packed);*result=0;return FGO_OK;
}
fgo_status fgo_vk_guest_shaders_mark_validated(fgo_vk_guest_shaders *g,uint32_t id){program *p=g?find_program(g,id):NULL;if(!p||!p->linked)return FGO_INVALID;p->validated=1;return FGO_OK;}
fgo_status fgo_vk_guest_shaders_stages(fgo_vk_guest_shaders *g,uint32_t id,VkPipelineShaderStageCreateInfo *out,uint32_t capacity,uint32_t *count){program *p=g?find_program(g,id):NULL;if(!p||!p->prepared||!out||!count||capacity<p->count)return FGO_INVALID;*count=p->count;for(uint32_t i=0;i<p->count;++i){memset(&out[i],0,sizeof out[i]);out[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;out[i].stage=stage_flag(p->stages[i]->stage);out[i].module=(p->variants[i]?p->variants[i]:p->stages[i])->module;out[i].pName="main";}return FGO_OK;}
static int vertex_clip_proof(const char *path){
 FILE *file=fopen(path,"rb");if(!file)return 0;char line[2048];uint32_t lines=0,seen=0;int valid=1;
 while(fgets(line,sizeof line,file)){
  if(++lines>4096||!strchr(line,'\n')){valid=0;break;}
  if(!strncmp(line,"VERTEX_CLIP_DEPTH\t",18)){size_t end=strcspn(line,"\r\n");line[end]=0;if(seen++||strcmp(line,"VERTEX_CLIP_DEPTH\t1\t37726\t37727")){valid=0;break;}}
 }
 if(ferror(file))valid=0;if(fclose(file))valid=0;return valid&&seen==1;
}
static int identical_loose_layout(const loose_stage *a,const loose_stage *b){
 return a->set==b->set&&a->binding==b->binding&&a->size==b->size&&a->native_size==b->native_size&&a->native_descriptor==b->native_descriptor&&a->count==b->count&&
     (!a->count||!memcmp(a->records,b->records,(size_t)a->count*sizeof *a->records));
}
fgo_status fgo_vk_guest_shaders_draw_stages(fgo_vk_guest_shaders *g,uint32_t id,uint32_t clip_depth,VkPipelineShaderStageCreateInfo *out,const char **paths,uint32_t capacity,uint32_t *count){
 if(count)*count=0;if(!shader_owner(g)||!out||!paths||!count)return FGO_INVALID;
 program *p=find_program(g,id);if(!p||!p->linked||!p->prepared||capacity<p->count)return FGO_INVALID;
 if(clip_depth!=0x935e&&clip_depth!=0x935f)return FGO_UNAVAILABLE;
 uint32_t vertex=6;if(!p->count||p->count>2)return FGO_UNAVAILABLE;
 for(uint32_t i=0;i<p->count;++i){if(p->stages[i]->stage==0x8b31)vertex=i;else if(p->stages[i]->stage!=0x8b30)return FGO_UNAVAILABLE;}
 if(vertex==6)return FGO_UNAVAILABLE;
 if(clip_depth==0x935e&&!p->draw_variants[vertex]){
  if(p->variants[vertex]||g->draw_clip_depth||g->link_producer)return FGO_UNAVAILABLE;
  shader *original=p->stages[vertex],*variant=calloc(1,sizeof *variant);if(!variant)return FGO_UNAVAILABLE;
  char saved[2048];snprintf(saved,sizeof saved,"%s",g->output);
  int n=snprintf(g->output,sizeof g->output,"%s/program-%u",saved,id);fgo_status status=FGO_OK;
  if(n<=0||(size_t)n>=sizeof g->output)status=FGO_INVALID;
  if(!status&&_mkdir(g->output)&&errno!=EEXIST)status=FGO_IO_ERROR;
  if(!status){n=snprintf(g->output,sizeof g->output,"%s/program-%u/draw-clip-935e",saved,id);if(n<=0||(size_t)n>=sizeof g->output)status=FGO_INVALID;}
  if(!status&&_mkdir(g->output)&&errno!=EEXIST)status=FGO_IO_ERROR;
  if(!status){variant->id=original->id;variant->stage=original->stage;variant->source=original->source;variant->bytes=original->bytes;g->draw_clip_depth=clip_depth;status=compile(g,variant);g->draw_clip_depth=0;}
  snprintf(g->output,sizeof g->output,"%s",saved);variant->source=NULL;variant->bytes=0;
  loose_stage reflected={0};
  if(!status&&!vertex_clip_proof(variant->layout))status=FGO_INVALID;
  if(!status)status=read_loose(g,variant,&reflected);
  if(!status&&!identical_loose_layout(&p->uniforms[vertex],&reflected))status=FGO_UNAVAILABLE;
  free_loose(&reflected);
  if(status){if(variant->compiled)release_shader(g,variant);else if(variant->module)g->destroy(g->env.device,variant->module,NULL);free(variant);return status;}
  p->draw_variants[vertex]=variant;
 }
 for(uint32_t i=0;i<p->count;++i){shader *s=clip_depth==0x935e&&i==vertex?p->draw_variants[i]:(p->variants[i]?p->variants[i]:p->stages[i]);
  if(!s||!s->compiled||!s->module)return FGO_DRIVER_ERROR;
  memset(&out[i],0,sizeof out[i]);out[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;out[i].stage=stage_flag(s->stage);out[i].module=s->module;out[i].pName="main";paths[i]=s->layout;
 }*count=p->count;return FGO_OK;
}
fgo_status fgo_vk_guest_shaders_close_report(fgo_vk_guest_shaders *g,fgo_vk_guest_shader_stats *out){if(!g||!g->env.owner_thread(g->env.user))return FGO_INVALID;for(uint32_t p=0;p<g->nprograms;++p)for(uint32_t i=0;i<g->programs[p].count;++i){free_loose(&g->programs[p].uniforms[i]);if(g->programs[p].variants[i]){release_shader(g,g->programs[p].variants[i]);free(g->programs[p].variants[i]);}if(g->programs[p].draw_variants[i]){release_shader(g,g->programs[p].draw_variants[i]);free(g->programs[p].draw_variants[i]);}}for(uint32_t i=0;i<g->nshaders;++i)if(g->shaders[i].id)release_shader(g,&g->shaders[i]);if(out)*out=g->stats;free(g);return FGO_OK;}
fgo_status fgo_vk_guest_shaders_close(fgo_vk_guest_shaders *g){return fgo_vk_guest_shaders_close_report(g,NULL);}
