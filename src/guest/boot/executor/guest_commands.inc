/* guest_commands.h in C++: used without the Rust library, and the reference of tests/commands_compare.cpp. */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include "guest_buffers.h"
#include "guest_commands.h"
struct fgo_commands{
    fgo_commands_host host;std::string directory;
    fgo_command_info table[512]={};uint32_t first=UINT32_MAX;
    FILE *trace=nullptr;uint64_t trace_rows=0;
    bool boundary_noted=false,range_known=false;uint64_t range_bytes=0;
    std::unordered_map<uint32_t,uint32_t> stages;uint32_t sources=0;
    fgo_commands_firsts firsts={};
};
static const fgo_command_info command_unknown={"unknown-slot",0,FGO_BINDS_NONE,0,0};
static void command_log(const fgo_commands *c,const char *format,...){char t[600];va_list l;va_start(l,format);vsnprintf(t,sizeof t,format,l);va_end(l);c->host.log(t);}
static bool command_in_image(const fgo_commands *c,uint64_t at){return at>=c->host.image&&at-c->host.image<c->host.image_bytes;}
static unsigned long long command_rva(const fgo_commands *c,uint64_t at){return command_in_image(c,at)?at-c->host.image:at;}
static uint64_t command_load(uint64_t at){uint64_t v;memcpy(&v,(const void*)at,8);return v;}
static uint64_t command_register(void *cpu,unsigned at){uint64_t v;memcpy(&v,(const char*)cpu+at,8);return v;}
static void command_return(void *cpu,uint64_t result,uint64_t sp){sp+=8;memcpy((char*)cpu+0,&result,8);memcpy((char*)cpu+0x20,&sp,8);}
static fgo_command_info command_named(const fgo_commands_host &host,const char *name){
    static const struct {const char *name;uint32_t it;} buffers[]={{"glBindBuffer",FGO_BUFFERS_BIND},{"glDeleteBuffers",FGO_BUFFERS_DELETE},
        {"glUnmapNamedBuffer",FGO_BUFFERS_UNMAP},{"glMapNamedBufferRange",FGO_BUFFERS_MAP_NAMED},{"glMapBufferRange",FGO_BUFFERS_MAP},
        {"glNamedBufferSubData",FGO_BUFFERS_SUBDATA},{"glFlushMappedNamedBufferRange",FGO_BUFFERS_FLUSH},{"glCopyNamedBufferSubData",FGO_BUFFERS_COPY},
        {"glGetNamedBufferParameterui64vNV",FGO_BUFFERS_PARAMETER},{"glMakeNamedBufferResidentNV",FGO_BUFFERS_RESIDENT}},
    keys[]={{"glActiveTexture",FGO_BINDS_ACTIVE_TEXTURE},{"glUseProgram",FGO_BINDS_NOTHING},{"glBindVertexArray",FGO_BINDS_NOTHING},
        {"glBindFramebuffer",FGO_BINDS_FIRST},{"glBindBuffer",FGO_BINDS_FIRST},{"glBufferAddressRangeNV",FGO_BINDS_BOTH},{"glBindBufferRange",FGO_BINDS_BOTH},
        {"glBindBufferBase",FGO_BINDS_BOTH},{"glBindTexture",FGO_BINDS_TEXTURE},{"glBindTextureUnit",FGO_BINDS_FIRST},{"glBindSampler",FGO_BINDS_FIRST}},
    flags[]={{"glMultiDrawElementsBaseVertex",FGO_COMMAND_LISTS},{"glShaderSource",FGO_COMMAND_SOURCE},{"glDispatchCompute",FGO_COMMAND_DRAW},
        {"glBufferAddressRangeNV",FGO_COMMAND_ADDRESS_RANGE},{"glBindBufferRange",FGO_COMMAND_BUFFER_RANGE},{"glBindBufferBase",FGO_COMMAND_BUFFER_BASE},
        {"glCreateShader",FGO_COMMAND_SHADER}};
    fgo_command_info info={name,0,FGO_BINDS_NONE,0,0};
    for(auto &x:buffers)if(!strcmp(name,x.name))info.buffers=x.it;
    for(auto &x:keys)if(!strcmp(name,x.name))info.key=x.it;
    for(auto &x:flags)if(!strcmp(name,x.name))info.flags|=x.it;
    if(!strncmp(name,"glDraw",6)||!strncmp(name,"glMultiDraw",11))info.flags|=FGO_COMMAND_DRAW;
    if(!info.buffers&&!(info.flags&(FGO_COMMAND_LISTS|FGO_COMMAND_SOURCE|FGO_COMMAND_SHADER)))info.arguments=host.arguments(name);
    return info;
}
fgo_commands *fgo_commands_create(const fgo_commands_host *host){
    auto c=new fgo_commands;c->host=*host;c->directory=host->directory;c->host.directory=nullptr;
    for(uint32_t i=0;i<host->slot_count;++i)if(host->slots[i].slot<c->first)c->first=host->slots[i].slot;
    /* the cells are one after the other in the image, 8 bytes each */
    for(uint32_t i=0;i<host->slot_count;++i){const auto &x=host->slots[i];const uint32_t at=x.slot-c->first;
        if((at&7)||at>>3>=512||c->table[at>>3].name)continue;c->table[at>>3]=command_named(*host,x.name);}
    c->host.slots=nullptr;
    if(host->trace&&(c->trace=fopen((c->directory+"/gfx_trace.tsv").c_str(),"wb"))!=nullptr)
        fprintf(c->trace,"seq\tpass\tname\tret\tfn\ta0\ta1\ta2\ta3\ta4\ta5\ta6\ta7\tx0\tx1\tx2\tx3\tresult\tnote\n");
    return c;
}
void fgo_commands_end(fgo_commands *c){if(c->trace)fclose(c->trace);c->trace=nullptr;}
void fgo_commands_destroy(fgo_commands *c){if(c)fgo_commands_end(c);delete c;}
const fgo_command_info *fgo_commands_info(const fgo_commands *c,uint32_t slot){
    const uint32_t at=slot-c->first;return (at&7)||at>>3>=512||!c->table[at>>3].name?&command_unknown:&c->table[at>>3];
}
static void command_range(fgo_commands *c,uint64_t kind,uint64_t index,uint64_t address,uint64_t bytes){
    /* the element range: the index source of the sprites' multi-draw */
    if((uint32_t)kind==0x8f29&&!(uint32_t)index){c->range_known=address!=0;c->range_bytes=address?bytes:0;}
}
int fgo_commands_direct(fgo_commands *c,void *queue,void *cpu,uint32_t slot){
    const fgo_command_info &info=*fgo_commands_info(c,slot);if(!info.arguments)return 0;
    const uint64_t a=command_register(cpu,8),b=command_register(cpu,0x10),d=command_register(cpu,0x80),e=command_register(cpu,0x88),sp=command_register(cpu,0x20);
    if(!c->host.direct(queue,info.name,info.arguments,a,b,d,e,(const uint64_t*)(sp+0x28)))return 0;
    if(info.flags&FGO_COMMAND_ADDRESS_RANGE)command_range(c,a,b,d,e);
    ++c->firsts.direct;command_return(cpu,0,sp);return 1;
}
static std::string command_source(fgo_commands *c,const fgo_stream_args &a,uint64_t ret){
    char note[160];const uint64_t strings=a.i[2],lengths=a.i[3];const uint32_t count=(uint32_t)a.i[1];
    if(count!=1||!strings){snprintf(note,sizeof note,"%u strings",count);return note;}
    const uint64_t at=command_load(strings);const char *text=(const char*)at;if(!text)return "null string";
    int32_t given=-1;if(lengths)memcpy(&given,(const void*)lengths,4);
    const size_t bytes=given>=0?(size_t)given:strlen(text);uint64_t hash=0xcbf29ce484222325ull;
    for(size_t i=0;i<bytes;++i)hash=(hash^(uint8_t)text[i])*0x100000001b3ull;
    const auto known=c->stages.find((uint32_t)a.i[0]);const uint32_t stage=known==c->stages.end()?0:known->second;const bool in_image=command_in_image(c,at);auto &f=c->firsts;
    if(!f.shader){f.shader=(uint32_t)command_rva(c,ret);f.shader_stage=stage;f.shader_bytes=(uint32_t)bytes;f.shader_in_image=in_image;
        command_log(c,"FIRST GUEST SHADER SOURCE: ret=%llx fn=%x stage=%x bytes=%zu source %s, fnv1a=%016llx",command_rva(c,ret),c->host.function(ret),stage,bytes,in_image?"inside the image (read-only data)":"in guest heap memory",(unsigned long long)hash);}
    snprintf(note,sizeof note,"stage %x bytes %zu fnv1a %016llx %s",stage,bytes,(unsigned long long)hash,in_image?"image":"heap");
    if(c->sources<4096){char name[64];snprintf(name,sizeof name,"/%04x_%016llx.glsl",stage,(unsigned long long)hash);
        const std::string folder=c->directory+"/shaders",path=folder+name;std::error_code e;std::filesystem::create_directory(folder,e);
        if(!std::filesystem::exists(path,e))if(FILE *file=fopen(path.c_str(),"wb")){fwrite(text,1,bytes,file);fclose(file);++c->sources;}}
    return note;
}
static void command_boundary(fgo_commands *c,const fgo_indexed_snapshot &s,uint64_t ret){
    c->boundary_noted=true;FILE *f=fopen((c->directory+"/indexed-draw-boundary.json").c_str(),"wb");if(!f)return;
    fprintf(f,"{\"scope\":\"DIAGNOSTIC_REACHED_CONTROL_ARRAYS_NOT_DRAW_PROOF\",\"callerRva\":%llu,\"functionRva\":%u,\"operation\":\"glMultiDrawElementsBaseVertex\",\"mode\":4,\"indexType\":5123,\"batchCount\":%d,\"totalIndices\":%llu,\"batches\":[",command_rva(c,ret),c->host.function(ret),s.drawcount,(unsigned long long)s.total_indices);
    for(int32_t i=0;i<s.drawcount;++i)fprintf(f,"%s{\"count\":%d,\"baseVertex\":%d,\"indexByteOffset\":%llu}",i?",":"",s.count[i],s.basevertex[i],(unsigned long long)s.indices[i]);
    fprintf(f,"]}\n");fclose(f);
}
uint32_t fgo_commands_call(fgo_commands *c,void *cpu,uint32_t slot,uint32_t *status){
    const fgo_command_info &info=*fgo_commands_info(c,slot);const auto &host=c->host;auto &f=c->firsts;
    const uint64_t sp=command_register(cpu,0x20),ret=command_load(sp);fgo_stream_args given={};
    given.i[0]=command_register(cpu,8);given.i[1]=command_register(cpu,0x10);given.i[2]=command_register(cpu,0x80);given.i[3]=command_register(cpu,0x88);
    memcpy(&given.i[4],(const void*)(sp+0x28),12*sizeof(uint64_t));for(unsigned k=0;k<4;++k)given.x[k]=command_register(cpu,0x1200+0x40*k);
    fgo_stream_args args=given;*status=0;const fgo_indexed_snapshot *lists=nullptr;uint64_t total=0;const bool indexed=info.flags&FGO_COMMAND_LISTS;
    if(indexed){
        lists=host.lists(cpu,&given,sp,ret,c->range_known,c->range_bytes);if(!lists||lists->status)return FGO_COMMANDS_LISTS;
        args.i[1]=(uint64_t)lists->count;args.i[3]=(uint64_t)lists->indices;args.i[4]=(uint32_t)lists->drawcount;args.i[5]=(uint64_t)lists->basevertex;
        total=lists->total_indices;if(total&&!c->boundary_noted)command_boundary(c,*lists,ret);
    }
    std::string note;
    if((info.flags&FGO_COMMAND_SOURCE)&&host.sources())note=command_source(c,args,ret);
    if(indexed&&c->trace)note="host snapshot: "+std::to_string(lists->drawcount)+" batches, "+std::to_string(total)+" indices";
    host.observe(cpu,&info,&given,ret,0);
    uint64_t result=0;*status=host.call(info.name,&args,&result);
    if(*status==FGO_UNAVAILABLE)return FGO_COMMANDS_UNKNOWN;
    if(*status)return FGO_COMMANDS_REFUSED;
    host.observe(cpu,&info,&given,ret,1);
    const uint32_t pass=host.pass();
    if(info.flags&FGO_COMMAND_SHADER)c->stages[(uint32_t)result]=(uint32_t)args.i[0];
    if(info.flags&FGO_COMMAND_ADDRESS_RANGE){command_range(c,args.i[0],args.i[1],args.i[2],args.i[3]);
        if(args.i[2]&&!f.address_consumer){f.address_consumer=(uint32_t)command_rva(c,ret);
            command_log(c,"FIRST RESOURCE ADDRESS CONSUMER: ret=%llx fn=%x kind=%x index=%u length=%llu pass=%u (address value private)",command_rva(c,ret),host.function(ret),(uint32_t)args.i[0],(uint32_t)args.i[1],(unsigned long long)args.i[3],pass);}}
    if((info.flags&FGO_COMMAND_DRAW)&&!f.draw&&(!indexed||total)){
        f.draw=(uint32_t)command_rva(c,ret);f.draw_function=host.function(ret);f.draw_mode=(uint32_t)args.i[0];f.draw_count=indexed?(uint32_t)total:(uint32_t)args.i[2];
        f.draw_instances=indexed?1:(uint32_t)args.i[3];f.draw_pass=pass;f.draw_indexed=indexed;f.draw_index_type=indexed?(uint32_t)args.i[2]:0;f.draw_batches=indexed?(uint32_t)args.i[4]:1;
        snprintf(f.draw_name,sizeof f.draw_name,"%s",info.name);
        command_log(c,"FIRST GUEST DRAW: %s ret=%llx fn=%x mode=%x a1=%llx a2=%llx a3=%llx loop pass=%u",info.name,command_rva(c,ret),f.draw_function,f.draw_mode,(unsigned long long)given.i[1],(unsigned long long)given.i[2],(unsigned long long)given.i[3],pass);}
    if(c->trace&&c->trace_rows<400000&&pass>=host.trace_from){
        fprintf(c->trace,"%llu\t%u\t%s\t%llx\t%x",(unsigned long long)++c->trace_rows,pass,info.name,command_rva(c,ret),host.function(ret));
        for(unsigned i=0;i<8;++i)fprintf(c->trace,"\t%llx",(unsigned long long)given.i[i]);
        for(unsigned i=0;i<4;++i)fprintf(c->trace,"\t%08x",(uint32_t)given.x[i]);
        fprintf(c->trace,"\t%llx\t%s\n",(unsigned long long)result,note.c_str());}
    command_return(cpu,result,sp);return FGO_COMMANDS_DONE;
}
int fgo_commands_watching(const fgo_commands *c){return c->trace||!c->firsts.draw||!c->firsts.address_consumer;}
void fgo_commands_firsts_get(const fgo_commands *c,fgo_commands_firsts *out){*out=c->firsts;}
