/* Shader/program replay through the Vulkan stream executor. FIXTURE tool.
 *
 *   guest_vk_link_replay <recorded-run-directory> <private-output-directory>
 *
 * Reads the command trace and the stage dumps of a recorded DIAGNOSTIC OpenGL
 * run (private, ignored build output) and issues only the shader and program
 * object commands to the real Vulkan stream executor on the real device, in
 * the recorded order, continuing after a rejected compile or link. It lists
 * every stage and program the executor refuses, which a boot run reports one
 * at a time. No guest code runs here, nothing is drawn, and a result is never
 * a boot, draw or frame milestone. No shader text is part of this file. */
#include "graphics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NAMES=8192, FIELDS=19, LINE=4096 };
static void diagnostic(void *user,uint32_t severity,const char *message){FILE *f=user;if(f&&severity>=2){fprintf(f,"%s\n",message);fflush(f);}}
static uint32_t map[NAMES],stage_of[NAMES],compiled[NAMES];
static char identity[NAMES][28];
static uint64_t hex(const char *text){return strtoull(text,NULL,16);}
static int call(fgo_stream *s,const char *name,uint64_t a0,uint64_t a1,uint64_t a2,uint64_t a3,uint64_t *result){
    fgo_stream_args args={{a0,a1,a2,a3},{0}};uint64_t value=0;fgo_status status=fgo_stream_call(s,name,&args,&value);if(result)*result=value;return (int)status;
}
int main(int argc,char **argv){
    if(argc!=3){fprintf(stderr,"usage: guest_vk_link_replay <recorded-run-directory> <private-output-directory>\n");return 2;}
    char path[2048];snprintf(path,sizeof path,"%s/gfx_trace.tsv",argv[1]);FILE *trace=fopen(path,"rb");
    snprintf(path,sizeof path,"%s/replay-diagnostics.txt",argv[2]);FILE *log=fopen(path,"wb");
    snprintf(path,sizeof path,"%s/replay.tsv",argv[2]);FILE *out=fopen(path,"wb");
    if(!trace||!log||!out){fprintf(stderr,"cannot open trace or output\n");return 2;}
    fgo_device *device=NULL;fgo_stream *stream=NULL;fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{diagnostic,log}};
    if(fgo_device_create(2,&desc,&device)!=FGO_OK){fprintf(stderr,"Vulkan device unavailable\n");return 3;}
    if(fgo_device_stream_open(device,"guest-gl45",argv[2],&stream)!=FGO_OK||!stream){fprintf(stderr,"Vulkan stream unavailable\n");return 3;}
    static char line[LINE];unsigned stages=0,stage_ok=0,programs=0,program_ok=0,validated=0,rows=0;
    fprintf(out,"kind\trecorded_name\tstatus\tdetail\n");
    while(fgets(line,sizeof line,trace)){
        char *f[FIELDS];unsigned n=0;char *start=line;
        for(char *p=line;;++p){if(*p=='\t'||*p=='\n'||*p=='\r'||!*p){char c=*p;*p=0;if(n<FIELDS)f[n++]=start;if(c!='\t')break;start=p+1;}}
        if(n<18||!strcmp(f[0],"seq"))continue;++rows;
        const char *name=f[2];uint32_t a0=(uint32_t)hex(f[5]),a1=(uint32_t)hex(f[6]);uint64_t result=0;
        if(!strcmp(name,"glCreateShader")){
            uint32_t recorded=(uint32_t)hex(f[17]);if(recorded>=NAMES)continue;
            if(call(stream,name,a0,0,0,0,&result)){fprintf(out,"stage\t%x\tcreate-refused\t%x\n",recorded,a0);map[recorded]=0;continue;}
            map[recorded]=(uint32_t)result;stage_of[recorded]=a0;compiled[recorded]=0;identity[recorded][0]=0;
        }else if(!strcmp(name,"glShaderSource")){
            if(a0>=NAMES||!map[a0]||n<19)continue;
            char stage[16]={0},fnv[24]={0};if(sscanf(f[18],"stage %15s bytes %*u fnv1a %23s",stage,fnv)!=2)continue;
            snprintf(identity[a0],sizeof identity[a0],"%s_%s",stage,fnv);
            snprintf(path,sizeof path,"%s/shaders/%s_%s.glsl",argv[1],stage,fnv);FILE *source=fopen(path,"rb");if(!source){fprintf(out,"stage\t%x\tsource-missing\t%s\n",a0,identity[a0]);continue;}
            fseek(source,0,SEEK_END);long bytes=ftell(source);fseek(source,0,SEEK_SET);char *text=malloc((size_t)bytes+1);
            if(!text||fread(text,1,(size_t)bytes,source)!=(size_t)bytes){fclose(source);free(text);continue;}fclose(source);text[bytes]=0;
            const char *strings[1]={text};int32_t lengths[1]={(int32_t)bytes};
            int status=call(stream,name,map[a0],1,(uint64_t)(uintptr_t)strings,(uint64_t)(uintptr_t)lengths,NULL);free(text);
            if(status)fprintf(out,"stage\t%x\tsource-refused\t%s\n",a0,identity[a0]);
        }else if(!strcmp(name,"glCompileShader")){
            if(a0>=NAMES||!map[a0])continue;++stages;
            int status=call(stream,name,map[a0],0,0,0,NULL);int32_t value=0;
            if(!status)call(stream,"glGetShaderiv",map[a0],0x8b81,(uint64_t)(uintptr_t)&value,0,NULL);
            compiled[a0]=!status&&value==1;if(compiled[a0])++stage_ok;else fprintf(out,"stage\t%x\tcompile-refused:%d\t%s\n",a0,status,identity[a0]);
        }else if(!strcmp(name,"glCreateProgram")){
            uint32_t recorded=(uint32_t)hex(f[17]);if(recorded>=NAMES)continue;
            if(call(stream,name,0,0,0,0,&result)){map[recorded]=0;continue;}map[recorded]=(uint32_t)result;identity[recorded][0]=0;
        }else if(!strcmp(name,"glAttachShader")){
            if(a0>=NAMES||a1>=NAMES||!map[a0]||!map[a1])continue;
            size_t used=strlen(identity[a0]);if(used<sizeof identity[a0]-6)snprintf(identity[a0]+used,sizeof identity[a0]-used,"%s%x",used?"+":"",a1);
            if(call(stream,name,map[a0],map[a1],0,0,NULL))fprintf(out,"program\t%x\tattach-refused\t%x\n",a0,a1);
        }else if(!strcmp(name,"glLinkProgram")){
            if(a0>=NAMES||!map[a0])continue;++programs;
            int status=call(stream,name,map[a0],0,0,0,NULL);int32_t value=0;
            if(!status)call(stream,"glGetProgramiv",map[a0],0x8b82,(uint64_t)(uintptr_t)&value,0,NULL);
            if(!status&&value==1)++program_ok;else fprintf(out,"program\t%x\tlink-refused:%d\tstages %s\n",a0,status,identity[a0]);
            fprintf(log,"^ recorded program %x (stages %s) link status %d\n",a0,identity[a0],status);
        }else if(!strcmp(name,"glValidateProgram")){
            if(a0>=NAMES||!map[a0])continue;
            int status=call(stream,name,map[a0],0,0,0,NULL);if(!status)++validated;else fprintf(out,"program\t%x\tvalidate-refused:%d\tstages %s\n",a0,status,identity[a0]);
        }else if(!strcmp(name,"glDeleteShader")||!strcmp(name,"glDeleteProgram")){
            if(a0>=NAMES||!map[a0])continue;call(stream,name,map[a0],0,0,0,NULL);map[a0]=0;
        }
    }
    fprintf(out,"summary\trows %u\tstages %u accepted %u\tprograms %u linked %u validated %u\n",rows,stages,stage_ok,programs,program_ok,validated);
    printf("{\"rows\":%u,\"stages\":%u,\"stages_accepted\":%u,\"programs\":%u,\"programs_linked\":%u,\"programs_validated\":%u}\n",rows,stages,stage_ok,programs,program_ok,validated);
    fclose(trace);fclose(out);
    fgo_status closed=fgo_stream_close(stream);fgo_device_destroy(device);fclose(log);
    return closed==FGO_OK&&stages==stage_ok&&programs==program_ok?0:1;
}
