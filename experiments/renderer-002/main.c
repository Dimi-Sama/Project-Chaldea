#include "graphics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
typedef struct { const char *prefix; uint32_t captures,failed; } output;
static void log_message(void *user,uint32_t severity,const char *message){(void)user;fprintf(stderr,"[%u] %s\n",severity,message);}
static void capture(void *user,uint64_t frame,const uint8_t *rgba,uint64_t bytes) {
    output *out=user;char path[1024];snprintf(path,sizeof(path),"%s-%02" PRIu64 ".rgba",out->prefix,frame);
    FILE *file=fopen(path,"wb");if(!file){out->failed=1;return;}
    if(fwrite(rgba,1,(size_t)bytes,file)!=(size_t)bytes)out->failed=1;if(fclose(file))out->failed=1;out->captures++;
}
static fgo_status quad(fgo_device *d,fgo_id binding,float x0,float y0,float x1,float y1,float z,const float rgba[4],uint32_t clockwise,uint32_t blend,uint32_t depth,uint32_t write,uint32_t cull,uint32_t top_first) {
    fgo_semantic_vertex vertices[]={
        {x0,y0,z,0,0,{255,255,255,255}},{x1,y0,z,1,0,{255,255,255,255}},
        {x1,y1,z,1,1,{255,255,255,255}},{x0,y1,z,0,1,{255,255,255,255}}};
    if(top_first)for(uint32_t i=0;i<4;i++)vertices[i].v=1.f-vertices[i].v;
    /* An unused sentinel proves first_index selects the logical range. */
    uint16_t indices[]={UINT16_MAX,0,1,2,2,3,0};
    if(clockwise){indices[1]=0;indices[2]=2;indices[3]=1;indices[4]=2;indices[5]=0;indices[6]=3;}
    fgo_draw draw={0};fgo_buffer_view vertex;fgo_status s;
    if((s=fgo_frame_allocate(d,FGO_ARENA_VERTEX,sizeof(vertices),16,&vertex)))return s;
    if((s=fgo_frame_write(d,&vertex,vertices,sizeof(vertices))))return s;
    for(uint32_t i=0;i<3;i++){uint32_t offset=i==0?0:i==1?12:20;draw.vertices[i]=vertex;draw.vertices[i].offset+=offset;draw.vertices[i].length-=offset;draw.vertices[i].stride=sizeof(fgo_semantic_vertex);}
    if((s=fgo_frame_allocate(d,FGO_ARENA_VERTEX,sizeof(indices),2,&draw.indices)))return s;
    if((s=fgo_frame_write(d,&draw.indices,indices,sizeof(indices))))return s;
    fgo_draw_uniform uniform;memcpy(uniform.rgba,rgba,sizeof(uniform.rgba));
    if((s=fgo_frame_allocate(d,FGO_ARENA_UNIFORM,sizeof(uniform),256,&draw.uniform)))return s;
    if((s=fgo_frame_write(d,&draw.uniform,&uniform,sizeof(uniform))))return s;
    draw.index_count=6;draw.instance_count=1;draw.index_format=FGO_FORMAT_INDEX_U16;draw.first_index=1;
    draw.primitive=FGO_PRIMITIVE_TRIANGLES;draw.stream_count=3;draw.texture_sampler=binding;
    draw.blend=blend;draw.depth_test=depth;draw.depth_write=write;draw.cull_back=cull;
    return fgo_draw_record(d,&draw);
}
int main(int argc,char **argv) {
    if(argc!=3 || (strcmp(argv[1],"gl") && strcmp(argv[1],"vk"))){fprintf(stderr,"usage: renderer-002 gl|vk output-prefix\n");return 2;}
    output out={argv[2],0,0};fgo_device_desc desc={128,128,4*1024*1024,8*1024*1024,capture,&out,{log_message,NULL}};
    fgo_device *device=NULL;fgo_status status=fgo_device_create(!strcmp(argv[1],"gl")?1:2,&desc,&device);
    fgo_id checker=0,white=0,a=0,b=0,sampler=0,checker_binding=0,white_binding=0,a_binding=0,b_binding=0;
    const uint8_t pixels[]={255,0,0,255,0,255,0,255,0,0,255,255,255,255,255,255};
    const uint8_t white_pixel[]={255,255,255,255};
    fgo_texture_desc image={2,2,FGO_FORMAT_RGBA8_UNORM,0,pixels,sizeof(pixels)};
#define STEP(expression) do { if(!status)status=(expression); } while(0)
    STEP(fgo_texture_create(device,&image,&checker));image=(fgo_texture_desc){1,1,FGO_FORMAT_RGBA8_UNORM,0,white_pixel,4};STEP(fgo_texture_create(device,&image,&white));
    image=(fgo_texture_desc){128,128,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};STEP(fgo_texture_create(device,&image,&a));STEP(fgo_texture_create(device,&image,&b));
    fgo_sampler_desc sampling={FGO_FILTER_NEAREST,FGO_WRAP_CLAMP};STEP(fgo_sampler_create(device,&sampling,&sampler));
    STEP(fgo_texture_sampler_create(device,checker,sampler,&checker_binding));STEP(fgo_texture_sampler_create(device,white,sampler,&white_binding));
    STEP(fgo_texture_sampler_create(device,a,sampler,&a_binding));STEP(fgo_texture_sampler_create(device,b,sampler,&b_binding));
    const float one[]={1,1,1,1},red[]={1,0,0,1},green[]={0,1,0,1},yellow[]={1,1,0,1},blue_half[]={0,0,1,.5f},red_half[]={1,0,0,.5f};
    for(uint32_t frame=1;frame<=9 && !status;frame++) {
        STEP(fgo_frame_begin(device));
        fgo_buffer_view rejected;
        if(!status && (fgo_frame_allocate(device,0,desc.vertex_segment_bytes+1,16,&rejected)!=FGO_UNAVAILABLE || fgo_frame_allocate(device,1,desc.uniform_segment_bytes+1,256,&rejected)!=FGO_UNAVAILABLE))status=FGO_DRIVER_ERROR;
        float tint[4]={1,1,1,1};if(frame%3==2){tint[0]=.5f;tint[2]=.5f;}if(frame%3==0)tint[1]=.5f;
        fgo_pass pass={a,{0,0,0,0},1};STEP(fgo_pass_begin(device,&pass));
        STEP(quad(device,checker_binding,-.75f,-.75f,.75f,.75f,.7f,tint,0,0,1,1,1,0));
        STEP(quad(device,white_binding,-.75f,-.75f,.75f,.75f,.9f,red,0,0,1,1,1,0));
        STEP(quad(device,white_binding,-.75f,-.5f,-.25f,.5f,.3f,green,0,0,1,1,1,0));
        STEP(quad(device,white_binding,-.75f,-.5f,-.25f,.5f,.4f,red,0,0,1,1,1,0));
        STEP(quad(device,white_binding,.25f,-.5f,.75f,0,.1f,yellow,1,0,1,1,1,0));
        STEP(quad(device,white_binding,0,0,.75f,.75f,.2f,blue_half,0,1,1,0,1,0));
        STEP(quad(device,white_binding,.75f,.75f,1,1,.2f,red_half,0,1,1,0,1,0));
        pass.target=b;STEP(fgo_pass_begin(device,&pass));STEP(quad(device,a_binding,-1,-1,1,1,0,one,0,0,0,0,0,1));
        /* Alternate one/two copies so an orientation error cannot cancel itself. */
        if(frame%2==0){pass.target=a;STEP(fgo_pass_begin(device,&pass));STEP(quad(device,b_binding,-1,-1,1,1,0,one,0,0,0,0,0,1));}
        STEP(fgo_frame_flush(device));STEP(fgo_frame_end(device));
        fgo_frame_stats stats={0};fgo_device_stats(device,&stats);if(!status && stats.submitted-stats.completed>2)status=FGO_DRIVER_ERROR;
    }
    /* Binding references preserve their texture/sampler dependencies in flight. */
    fgo_id handles[]={checker_binding,white_binding,a_binding,b_binding,checker,white,a,b,sampler};
    for(uint32_t i=0;i<sizeof(handles)/sizeof(handles[0]);i++)if(handles[i])STEP(fgo_resource_release(device,handles[i]));
    STEP(fgo_device_drain(device));fgo_frame_stats stats={0};fgo_device_stats(device,&stats);
    if(!status && (out.failed || out.captures!=9 || stats.submitted!=9 || stats.completed!=9 || stats.slot_reuses!=7 || stats.deferred_deletions!=9))status=FGO_DRIVER_ERROR;
    char path[1024];snprintf(path,sizeof(path),"%s-stats.json",out.prefix);FILE *file=fopen(path,"wb");
    if(file){fprintf(file,"{\"backend\":\"%s\",\"status\":%u,\"frames\":%" PRIu64 ",\"completed\":%" PRIu64 ",\"captures\":%u,\"slot_reuses\":%" PRIu64 ",\"polls\":%" PRIu64 ",\"pending_polls\":%" PRIu64 ",\"vertex_peak\":%" PRIu64 ",\"uniform_peak\":%" PRIu64 ",\"deferred_deletions\":%" PRIu64 "}\n",argv[1],status,stats.submitted,stats.completed,out.captures,stats.slot_reuses,stats.polls,stats.pending_polls,stats.vertex_peak,stats.uniform_peak,stats.deferred_deletions);if(fclose(file))status=FGO_IO_ERROR;}else status=FGO_IO_ERROR;
    fgo_device_destroy(device);printf("backend=%s semantic-status=%u frames=%u\n",argv[1],status,out.captures);return status?1:0;
}
