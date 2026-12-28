/* Vulkan renderer, guest executor: the diagnostics (watch.rs is the Rust version). What the environment asks to know of the passes and draws, the dumps of whole
 * frames, the captures of what is presented, and the report of the run. Read-only with respect to the game. */
#include "vk_gl.h"
#include "vk_gl_command.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <string.h>
#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__)
#include <x86intrin.h>
#endif

extern "C" { extern unsigned fgo_gl_capture_burst,fgo_gl_capture_stride; }

namespace fgovk {
const std::vector<float> &frame_times(GLExec *); const std::map<std::string,uint32_t> &frame_notes(GLExec *); /* vk_gl_frame.cpp */
/* FGO_VK_DUMP_FRAME=<present number> writes every attachment of every
 * render pass of that frame, after the pass, to <run>/vkdump_<n>/ (private run output: game imagery, never committed), with
 * an index of passes, programs, draws and per-channel value ranges (min, max, NaN / Inf counts). Read-only with respect to
 * the game: copies of finished attachments only. */
struct DumpItem { uint32_t pass,slot,texture,draws;VkFormat format;uint32_t w,h;VkBuffer buffer=VK_NULL_HANDLE;Allocation mem;std::string programs;bool depth; };
struct DumpState { std::vector<uint64_t> frames; uint64_t frame=0;bool active=false;uint32_t pass=0,pass_draws=0;std::string pass_programs;std::vector<DumpItem> items;std::vector<std::string> log;
                   AttachmentRef atts[10];uint32_t att_count=0;bool att_depth[10]={}; };
struct Watch {
    /* FGO_VK_DIAG=<mode>:<pass>[,...] (diagnostic only, breaks the picture): the frame's N-th render pass gets a 1x1 scissor
       (scissor), a fragment shader that only writes constants (nofrag) or rasterizer discard (discard), to locate a pass's
       cost (vertex/binning or fragment work) on a GPU without counters. cur_pass: the open pass's position in the frame. */
    struct Diag { int32_t pass=-1; uint32_t mode=0; }; Diag diag[4]; uint32_t diag_count=0;
    uint64_t call_window[2]={0,0}; /* FGO_VK_CALL_TIMING_FROM / _TO */std::unordered_map<std::string,uint64_t> call_histogram;
    bool periodic_captures=true; uint64_t capture_every=0,capture_from=0,capture_to=0;
    /* FGO_VK_RENDER_CENSUS=N (diagnostic): every N-th present, the draws of that frame by render target size, layers, color
       attachment count / first format, depth, viewport size and draw framebuffer (0 = the default framebuffer). */
    uint64_t census_every=0; FILE *census_file=nullptr,*texture_file=nullptr; std::map<std::string,uint64_t> census;
    /* FGO_VK_PASS_CENSUS=N (diagnostic, opt-in, bounded): every N-th frame, one row per render pass in
       <run>/pass-census.tsv: target size, layers, attachment formats, draws, whether the pass opened with a full-area clear
       (an attachment a tile-based GPU loads for nothing: every pass begins with loadOp LOAD), the game's framebuffer
       invalidations since the previous pass (ignored by this executor, so the attachments are still stored), copies and
       blits, and the GPU time between two ALL_COMMANDS timestamps around the pass (they serialise the sampled frame). */
    struct PassCensus {
        uint64_t every=0, samples=0; VkQueryPool pool=VK_NULL_HANDLE; FILE *file=nullptr;
        bool active=false, pending=false; uint64_t present=0, serial=0; uint32_t invalidations=0, copies=0;
        struct Pass { uint32_t w,h,layers,colors,draws,invalidated_before,copies_before; int32_t color0,depth; bool any_op,clear_color,clear_depth; uint32_t slot; const char *ended_by; uint32_t target_id,end_detail; uint64_t verts; uint32_t tile_w,tile_h; uint32_t prog[6]; uint64_t prog_verts[6]; /* the programs with the most vertices */
                      /* per program slot: GPU draws, indexed ones, ones with more than one instance, repeats of a geometry (same
                         index buffer range, base vertex and vertex buffers) the same program already drew in this pass, and of
                         those the exact duplicates (also the same vertex-stage default uniforms: the same transforms) */
                      uint32_t prog_draws[6],prog_indexed[6],prog_instanced[6],prog_repeats[6],prog_dupes[6]; bool stats; };
        /* FGO_VK_PASS_STATS=1 with the census: one pipeline-statistics query per pass (input-assembly vertices and primitives,
           vertex shader invocations, clipping primitives, fragment shader invocations), when the device has the feature */
        VkQueryPool stats_pool=VK_NULL_HANDLE; bool stats_wanted=false;
        std::unordered_set<uint64_t> geometry,exact; /* the open pass's draws: program and geometry hash; with the vertex uniforms */
        uint32_t slot=UINT32_MAX,tile_w=0,tile_h=0; /* of the pass that begins */
        std::vector<Pass> passes;
        enum { MAX_PASSES=255, MAX_SAMPLES=400 };
    } pass_census;
    /* Opt-in bounded full framebuffer readback. Raw pixel changes include TAA jitter; never an animation/FPS oracle. */
    struct ContentRecord { uint64_t present,ticks,hash,readback_ticks; uint32_t width,height; };
    uint64_t content_from=0,content_count=0;
    std::vector<ContentRecord> content_records;
    DumpState dump;
};
static Watch &own(const GLExec *e){return *(Watch*)e->watch;}

/* ---------------------------------------------------------------- dumps */
static bool dumping(GLExec *e){return own(e).dump.frame&&e->presents+1==own(e).dump.frame;}
static void dump_note_draw(GLExec *e,Program *p){
    if(!dumping(e))return;own(e).dump.pass_draws++;
    char b[32];snprintf(b,sizeof b,"%u",p?p->name:0);std::string s=b;
    if(own(e).dump.pass_programs.find(" "+s+" ")==std::string::npos&&own(e).dump.pass_programs.size()<400)own(e).dump.pass_programs+=" "+s+" ";
}
static void dump_begin_pass(GLExec *e,const AttachmentRef *colors,uint32_t count,const AttachmentRef &depth){
    if(!dumping(e))return;own(e).dump.att_count=0;
    for(uint32_t k=0;k<count&&k<8;++k)if(colors[k].t){own(e).dump.atts[own(e).dump.att_count]=colors[k];own(e).dump.att_depth[own(e).dump.att_count++]=false;}
    if(depth.t){own(e).dump.atts[own(e).dump.att_count]=depth;own(e).dump.att_depth[own(e).dump.att_count++]=true;}
    own(e).dump.pass_draws=0;own(e).dump.pass_programs.clear();
}
/* after the pass's barrier: copies of its attachments to host memory */
static void dump_end_pass(GLExec *e){
    if(!dumping(e)||!own(e).dump.att_count)return;
    Device *d=e->d;uint32_t pass=own(e).dump.pass++;
    if(!own(e).dump.pass_draws){own(e).dump.att_count=0;return;}
    for(uint32_t k=0;k<own(e).dump.att_count;++k){
        AttachmentRef &a=own(e).dump.atts[k];Texture *t=a.t;if(!t||!t->allocated)continue;
        Texture *root=t->root?t->root:t;
        uint32_t w=std::max(1u,t->width>>a.level),h=std::max(1u,t->height>>a.level);
        uint32_t bpp=t->format==VK_FORMAT_R16G16B16A16_SFLOAT||t->format==VK_FORMAT_D32_SFLOAT_S8_UINT?8:t->format==VK_FORMAT_R32G32B32A32_SFLOAT?16:
                     t->format==VK_FORMAT_R16G16_SFLOAT?4:t->format==VK_FORMAT_R8G8_UNORM||t->format==VK_FORMAT_R16_SFLOAT?2:t->format==VK_FORMAT_R8_UNORM?1:4;
        if(own(e).dump.att_depth[k])bpp=4;
        DumpItem it{pass,k,t->name,own(e).dump.pass_draws,t->format,w,h};it.programs=own(e).dump.pass_programs;it.depth=own(e).dump.att_depth[k];
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=(uint64_t)w*h*bpp;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if(d->fn.CreateBuffer(d->device,&bi,nullptr,&it.buffer)!=VK_SUCCESS)continue;
        VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,it.buffer,&req);
        if(!vk_allocate(d,POOL_BUFFER,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,VK_MEMORY_PROPERTY_HOST_CACHED_BIT),&it.mem,false)){d->fn.DestroyBuffer(d->device,it.buffer,nullptr);continue;}
        d->fn.BindBufferMemory(d->device,it.buffer,it.mem.memory,it.mem.offset);
        VkBufferImageCopy c{};c.imageSubresource={(VkImageAspectFlags)(it.depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT),t->view_min_level+a.level,t->view_min_layer+(uint32_t)std::max(0,a.layer),1};c.imageExtent={w,h,1};
        d->fn.CmdCopyImageToBuffer(e->bound_cmd,root->image,VK_IMAGE_LAYOUT_GENERAL,it.buffer,1,&c);
        own(e).dump.items.push_back(it);
    }
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};mb.srcStageMask=VK_PIPELINE_STAGE_2_COPY_BIT;mb.srcAccessMask=VK_ACCESS_2_TRANSFER_READ_BIT;
    mb.dstStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;mb.dstAccessMask=VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.memoryBarrierCount=1;di.pMemoryBarriers=&mb;d->fn.CmdPipelineBarrier2(e->bound_cmd,&di);
    char b[200];snprintf(b,sizeof b,"pass %u: %u draws, programs%s",pass,own(e).dump.pass_draws,own(e).dump.pass_programs.c_str());own(e).dump.log.push_back(b);
    own(e).dump.att_count=0;
}
static void dump_note(GLExec *e,const char *what){if(dumping(e))own(e).dump.log.push_back(what);}
static float half_to_float(uint16_t h){uint32_t s=(h>>15)&1,ex=(h>>10)&31,m=h&1023;float v;
    if(ex==0)v=ldexpf((float)m,-24);else if(ex==31)v=m?NAN:INFINITY;else v=ldexpf((float)(m|1024),(int)ex-25);return s?-v:v;}
static float uf11(uint32_t v){uint32_t ex=(v>>6)&31,m=v&63;if(ex==0)return ldexpf((float)m,-20);if(ex==31)return m?NAN:INFINITY;return ldexpf((float)(m|64),(int)ex-21);}
static float uf10(uint32_t v){uint32_t ex=(v>>5)&31,m=v&31;if(ex==0)return ldexpf((float)m,-19);if(ex==31)return m?NAN:INFINITY;return ldexpf((float)(m|32),(int)ex-20);}
static void dump_write(GLExec *e){
    if(own(e).dump.items.empty()&&own(e).dump.log.empty())return;
    Device *d=e->d;vk_drain_deferred(d);
    char dir[1200];snprintf(dir,sizeof dir,"%s/vkdump_%llu",e->capture_dir.c_str(),(unsigned long long)own(e).dump.frame);fgo_host_mkdir(dir);
    char ip[1300];snprintf(ip,sizeof ip,"%s/index.tsv",dir);FILE *idx=fopen(ip,"wb");
    if(idx){fprintf(idx,"# frame %llu\n",(unsigned long long)own(e).dump.frame);for(auto &l:own(e).dump.log)fprintf(idx,"# %s\n",l.c_str());
        fprintf(idx,"file\tpass\tslot\ttexture\tformat\tw\th\tdraws\tmin_r\tmax_r\tmin_g\tmax_g\tmin_b\tmax_b\tmin_a\tmax_a\tnan\tinf\tprograms\n");}
    for(auto &it:own(e).dump.items){
        const size_t bpp=it.format==VK_FORMAT_D32_SFLOAT_S8_UINT?8:4;const uint8_t *src=(const uint8_t*)it.mem.mapped;std::vector<float> px((size_t)it.w*it.h*4,0.0f);
        for(size_t i=0;i<(size_t)it.w*it.h;++i){float *o=&px[i*4];o[3]=1.0f;
            if(it.depth){memcpy(&o[0],src+i*4,4);o[1]=o[2]=o[0];continue;}
            switch(it.format){
            case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:for(int c=0;c<4;++c)o[c]=src[i*4+c]/255.0f;break;
            case VK_FORMAT_R16G16B16A16_SFLOAT:for(int c=0;c<4;++c){uint16_t h;memcpy(&h,src+i*8+c*2,2);o[c]=half_to_float(h);}break;
            case VK_FORMAT_R32G32B32A32_SFLOAT:memcpy(o,src+i*16,16);break;
            case VK_FORMAT_R16G16_SFLOAT:for(int c=0;c<2;++c){uint16_t h;memcpy(&h,src+i*4+c*2,2);o[c]=half_to_float(h);}o[2]=0;break;
            case VK_FORMAT_R16G16_UNORM:for(int c=0;c<2;++c){uint16_t h;memcpy(&h,src+i*4+c*2,2);o[c]=h/65535.0f;}o[2]=0;break;
            case VK_FORMAT_R16_SFLOAT:{uint16_t h;memcpy(&h,src+i*2,2);o[0]=o[1]=o[2]=half_to_float(h);}break;
            case VK_FORMAT_R32_SFLOAT:memcpy(&o[0],src+i*4,4);o[1]=o[2]=o[0];break;
            case VK_FORMAT_R8_UNORM:o[0]=o[1]=o[2]=src[i]/255.0f;break;
            case VK_FORMAT_R8G8_UNORM:o[0]=src[i*2]/255.0f;o[1]=src[i*2+1]/255.0f;o[2]=0;break;
            case VK_FORMAT_B10G11R11_UFLOAT_PACK32:{uint32_t v;memcpy(&v,src+i*4,4);o[0]=uf11(v&2047);o[1]=uf11((v>>11)&2047);o[2]=uf10(v>>22);}break;
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32:{uint32_t v;memcpy(&v,src+i*4,4);o[0]=(v&1023)/1023.0f;o[1]=((v>>10)&1023)/1023.0f;o[2]=((v>>20)&1023)/1023.0f;o[3]=(v>>30)/3.0f;}break;
            default:{uint32_t v;memcpy(&v,src+i*bpp,4);o[0]=(v&255)/255.0f;o[1]=((v>>8)&255)/255.0f;o[2]=((v>>16)&255)/255.0f;}break;}
        }
        float mn[4]={INFINITY,INFINITY,INFINITY,INFINITY},mx[4]={-INFINITY,-INFINITY,-INFINITY,-INFINITY};uint64_t nans=0,infs=0;
        for(size_t i=0;i<px.size();++i){float v=px[i];if(v!=v){nans++;continue;}if(isinf(v)){infs++;continue;}int c=(int)(i&3);if(v<mn[c])mn[c]=v;if(v>mx[c])mx[c]=v;}
        char name[64];snprintf(name,sizeof name,"%03u_%u_t%u%s.bmp",it.pass,it.slot,it.texture,it.depth?"_depth":"");
        char path[1400];snprintf(path,sizeof path,"%s/%s",dir,name);
        {const char *raw=getenv("FGO_VK_DUMP_RAW"); /* =1: also the decoded values, w*h RGBA float32, rows as the image stores them */
         if(raw&&*raw=='1'){char rp[1420];snprintf(rp,sizeof rp,"%s.f32",path);FILE *rf=fopen(rp,"wb");if(rf){fwrite(px.data(),sizeof(float),px.size(),rf);fclose(rf);}}}
        FILE *f=fopen(path,"wb");
        if(f){uint32_t row=(it.w*3+3)&~3u,size=54+row*it.h;uint8_t hd[54]={'B','M'};memcpy(hd+2,&size,4);hd[10]=54;hd[14]=40;memcpy(hd+18,&it.w,4);memcpy(hd+22,&it.h,4);hd[26]=1;hd[28]=24;
            fwrite(hd,1,54,f);std::vector<uint8_t> line(row,0);
            float lo=it.depth?mn[0]:0.0f,hi=it.depth?mx[0]:1.0f;if(hi<=lo)hi=lo+1e-6f;
            for(uint32_t y=0;y<it.h;++y){for(uint32_t x=0;x<it.w;++x){const float *o=&px[((size_t)y*it.w+x)*4];
                for(int c=0;c<3;++c){float v=(o[2-c]-lo)/(hi-lo);if(v!=v)v=1.0f;line[3*x+c]=(uint8_t)(std::min(1.0f,std::max(0.0f,v))*255.0f+0.5f);}}
                fwrite(line.data(),1,row,f);}
            fclose(f);}
        if(idx)fprintf(idx,"%s\t%u\t%u\t%u\t%d\t%u\t%u\t%u\t%g\t%g\t%g\t%g\t%g\t%g\t%g\t%g\t%llu\t%llu\t%s\n",name,it.pass,it.slot,it.texture,(int)it.format,it.w,it.h,it.draws,
            mn[0],mx[0],mn[1],mx[1],mn[2],mx[2],mn[3],mx[3],(unsigned long long)nans,(unsigned long long)infs,it.programs.c_str());
        d->fn.DestroyBuffer(d->device,it.buffer,nullptr);vk_free(d,it.mem);
    }
    if(idx)fclose(idx);
    /* texture handles: slot -> texture / sampler state */
    {char hp[1300];snprintf(hp,sizeof hp,"%s/handles.tsv",dir);FILE *hf=fopen(hp,"wb");
     if(hf){fprintf(hf,"slot\ttexture\tsampler\tresident\tformat\tw\th\tlayers\ttarget\tcompare\tmin\tmag\twrap\n");
        TextureHandle h;for(size_t k=1;handle_at(e,k,&h);++k){if(!h.live)continue;Texture *t=tex_get(e,h.texture);
            const SamplerState *st=h.sampler?sampler_get(e,h.sampler):nullptr;if(!st&&t)st=&t->params;
            fprintf(hf,"%zx\t%u\t%u\t%d\t%d\t%u\t%u\t%u\t%x\t%x\t%x\t%x\t%x\n",k,h.texture,h.sampler,(int)h.resident,t?(int)t->format:-1,t?t->width:0,t?t->height:0,t?t->layers:0,t?t->target:0,
                st?st->compare_mode:0,st?st->min_filter:0,st?st->mag_filter:0,st?st->wrap_s:0);}
        fclose(hf);}}
/* program -> shader sources, as the run's shaders/<stage>_<fnv1a>.glsl files name them */
    {char pp[1300];snprintf(pp,sizeof pp,"%s/programs.tsv",dir);FILE *pf=fopen(pp,"wb");
     if(pf){fprintf(pf,"program\tlinked\tstages\n");
        for(Program *x:program_list(e)){fprintf(pf,"%u\t%d\t",x->name,(int)x->linked);
            for(const Shader *s:x->attached){uint64_t h=0xcbf29ce484222325ULL;for(unsigned char c:s->source){h^=c;h*=0x100000001b3ULL;}fprintf(pf,"%04x_%016llx ",s->type,(unsigned long long)h);}
            fprintf(pf,"\n");}
        fclose(pf);}}
    char m[1400];snprintf(m,sizeof m,"vulkan executor: frame %llu dumped to %s (%zu attachments)",(unsigned long long)own(e).dump.frame,dir,own(e).dump.items.size());fgo_log(e->log,0,m);
    own(e).dump.items.clear();own(e).dump.log.clear();own(e).dump.frame=0;own(e).dump.pass=0;
    if(!own(e).dump.frames.empty()){own(e).dump.frame=own(e).dump.frames.front();own(e).dump.frames.erase(own(e).dump.frames.begin());}
}

/* ---------------------------------------------------------------- FGO_VK_PASS_CENSUS (diagnostic, vk_gl.h PassCensus) */
using PassCensus=Watch::PassCensus;
static bool pass_census_open(const GLExec *e){const PassCensus &pc=own(e).pass_census;return pc.active&&!pc.passes.empty()&&!(pc.passes.back().slot&0x80000000u);}
/* a clear: was it the pass's first operation, over the whole render area? */
static void pass_census_clear(GLExec *e,bool all_colors,bool depth,const VkRect2D &r){
    if(!pass_census_open(e))return;PassCensus::Pass &p=own(e).pass_census.passes.back();
    const bool full=r.offset.x==0&&r.offset.y==0&&r.extent.width==e->render_width&&r.extent.height==e->render_height;
    if(!p.any_op&&full){p.clear_color=all_colors;p.clear_depth=depth;}
    p.any_op=true;
}
static void pass_census_verts(GLExec *e,uint64_t n){
    if(!pass_census_open(e))return;PassCensus::Pass &p=own(e).pass_census.passes.back();p.verts+=n;
    const uint32_t name=e->active_program?e->active_program->name:0;uint32_t k=0;
    for(;k<6&&p.prog_verts[k]&&p.prog[k]!=name;++k){}
    if(k<6){p.prog[k]=name;p.prog_verts[k]+=n;}
}
/* one GPU draw of the open pass (FGO_VK_PASS_CENSUS): its kind and whether the program already drew this geometry here */
static void pass_census_geom(GLExec *e,bool indexed,uint32_t instances,uint64_t index_buffer,uint64_t first,uint64_t count,int64_t base_vertex,uint64_t vertex_hash){
    if(!pass_census_open(e))return;PassCensus &pc=own(e).pass_census;PassCensus::Pass &p=pc.passes.back();
    const uint32_t name=e->active_program?e->active_program->name:0;uint32_t k=0;
    for(;k<6&&p.prog_verts[k]&&p.prog[k]!=name;++k){}
    if(k>=6||p.prog[k]!=name)return;
    p.prog_draws[k]++;if(indexed)p.prog_indexed[k]++;if(instances>1)p.prog_instanced[k]++;
    uint64_t h=0xcbf29ce484222325ULL;auto mix=[&](uint64_t v){h^=v;h*=0x100000001b3ULL;h^=h>>29;};
    mix(name);mix(indexed);mix(instances);mix(index_buffer);mix(first);mix(count);mix((uint64_t)base_vertex);mix(vertex_hash);
    if(pc.geometry.insert(h).second)return;
    p.prog_repeats[k]++;
    const Program *pr=e->active_program;
    if(pr)for(uint32_t k=0;k<pr->block_size[ST_VERTEX];++k){h^=pr->block[ST_VERTEX][k];h*=0x100000001b3ULL;}
    if(!pc.exact.insert(h).second)p.prog_dupes[k]++;
}
static uint32_t diag_mode(const GLExec *e){for(uint32_t i=0;i<own(e).diag_count;++i)if(own(e).diag[i].pass==(int32_t)e->cur_pass)return own(e).diag[i].mode;return 0;}
static void pass_census_draw(GLExec *e){if(pass_census_open(e)){PassCensus::Pass &p=own(e).pass_census.passes.back();p.draws++;p.any_op=true;}}
static void census_note(GLExec *e){
    if((e->presents+1)%own(e).census_every)return;
    char k[200];snprintf(k,sizeof k,"%u\t%u\t%u\t%u\t%d\t%d\t%dx%d\t%u",e->render_width,e->render_height,e->render_layers,e->render_color_count,
        (int)e->render_colors[0],(int)e->render_depth,e->s.viewport[2],e->s.viewport[3],e->s.draw_fb);
    ++own(e).census[k];
}
uint32_t draw_watch(GLExec *e){
    return (dumping(e)?WATCH_TEXT|WATCH_DRAWS|WATCH_PASSES:0u)|(own(e).pass_census.active?WATCH_PASSES:0u)|(own(e).census_every?WATCH_TEXTURES:0u)|(e->temporal?WATCH_DRAWS:0u)|(own(e).census_every||own(e).pass_census.active?WATCH_COUNTS:0u)|
           (e->d->call_timing&&e->presents>=own(e).call_window[0]&&e->presents<own(e).call_window[1]?WATCH_TIMES:0u)|(own(e).diag_count?WATCH_MODES|diag_mode(e)<<8:0u);}
void draw_prepared(GLExec *e,Program *p){dump_note_draw(e,p);temporal_noted(e,p);}
void draw_text(GLExec *e,const char *what){dump_note(e,what);}
void draw_counted(GLExec *e,const Drawn &w){pass_census_verts(e,w.vertices);
    if(w.geometry&&own(e).pass_census.active)pass_census_geom(e,w.indexed,w.instances,w.index_buffer,w.first,w.count,w.base_vertex,w.vertex_hash);}
void draw_done(GLExec *e){if(own(e).census_every)census_note(e);if(own(e).pass_census.active)pass_census_draw(e);}
/* the first timestamp of a pass is after every earlier command; slot UINT32_MAX: this pass is not sampled */
void pass_step(GLExec *e,PassStep step,const PassBegin *b){
    Device *d=e->d;PassCensus &pc=own(e).pass_census;
    switch(step){
    case PASS_OPENING:
        pc.slot=UINT32_MAX;pc.tile_w=pc.tile_h=0;if(!pc.active||pc.passes.size()>=PassCensus::MAX_PASSES)break;
        pc.slot=2*(uint32_t)pc.passes.size();d->fn.CmdWriteTimestamp2(e->bound_cmd,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,pc.pool,pc.slot);
#ifdef VK_QCOM_tile_properties
        if(d->tile_properties){VkTilePropertiesQCOM tp{VK_STRUCTURE_TYPE_TILE_PROPERTIES_QCOM};
            if(((PFN_vkGetDynamicRenderingTilePropertiesQCOM)d->tile_properties)(d->device,b->info,&tp)==VK_SUCCESS){pc.tile_w=tp.tileSize.width;pc.tile_h=tp.tileSize.height;}}
#endif
        break;
    case PASS_OPENED:
        if(pc.slot!=UINT32_MAX){PassCensus::Pass p{};
            p.w=e->render_width;p.h=e->render_height;p.layers=e->render_layers;p.colors=e->render_color_count;p.color0=(int32_t)e->render_colors[0];
            p.depth=(int32_t)e->render_depth;p.invalidated_before=pc.invalidations;p.copies_before=pc.copies;p.slot=pc.slot;pc.invalidations=0;pc.copies=0;
            {uint32_t hsh=2166136261u;const unsigned char *ch=(const unsigned char*)b->key;for(uint32_t k=0;k<b->key_words*8;++k)hsh=(hsh^ch[k])*16777619u;p.target_id=hsh;} /* the attachments (views, size, count) */
            p.tile_w=pc.tile_w;p.tile_h=pc.tile_h;pc.geometry.clear();pc.exact.clear();
            if(pc.stats_pool){d->fn.CmdBeginQuery(e->bound_cmd,pc.stats_pool,p.slot/2,0);p.stats=true;}
            pc.passes.push_back(p);}
        dump_begin_pass(e,b->colors,b->count,b->depth);break;
    case PASS_ENDING:if(pass_census_open(e)&&pc.passes.back().stats)d->fn.CmdEndQuery(e->bound_cmd,pc.stats_pool,pc.passes.back().slot/2);break;
    case PASS_ENDED:
        if(pass_census_open(e)){PassCensus::Pass &p=pc.passes.back();d->fn.CmdWriteTimestamp2(e->bound_cmd,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,pc.pool,p.slot+1);
            p.slot|=0x80000000u;p.ended_by=e->end_reason?e->end_reason:"other";p.end_detail=e->end_detail;} /* closed */
        break;
    case PASS_VISIBLE:dump_end_pass(e);break;}
}
void pass_cleared(GLExec *e,bool all_colors,bool depth,const VkRect2D &r){pass_census_clear(e,all_colors,depth,r);}
void pass_counted(GLExec *e,PassCount what){PassCensus &pc=own(e).pass_census;if(pc.active)++(what==PASS_COPY?pc.copies:pc.invalidations);}
/* FGO_VK_RENDER_CENSUS: every texture / target allocation with its size */
void texture_stored(GLExec *e,const Texture *t,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t depth){
    if(e->capture_dir.empty())return;
    if(!own(e).texture_file){own(e).texture_file=fopen((e->capture_dir+"/texture-census.tsv").c_str(),"wb");if(own(e).texture_file)fputs("present\tname\ttarget\tinternal\tw\th\tdepth\tlevels\n",own(e).texture_file);}
    if(FILE *f=own(e).texture_file){fprintf(f,"%llu\t%u\t0x%x\t0x%x\t%u\t%u\t%u\t%u\n",(unsigned long long)e->presents,t->name,t->target,internal,w,h,depth,levels);fflush(f);}
}
/* ---------------------------------------------------------------- captures */
static void write_bmp(GLExec *e,const uint8_t *rgba,uint32_t w,uint32_t h,uint64_t present){
    char path[1200];snprintf(path,sizeof path,"%s/present_%06llu.bmp",e->capture_dir.c_str(),(unsigned long long)present);
    FILE *f=fopen(path,"wb");if(!f)return;
    uint32_t row=(w*3+3)&~3u,size=54+row*h;uint8_t header[54]={'B','M'};
    memcpy(header+2,&size,4);header[10]=54;header[14]=40;memcpy(header+18,&w,4);memcpy(header+22,&h,4);header[26]=1;header[28]=24;
    fwrite(header,1,54,f);std::vector<uint8_t> line(row,0);
    /* row 0 of the frame is its bottom row, as in a bottom-up BMP (the same file the GL executor writes) */
    for(uint32_t y=0;y<h;++y){const uint8_t *s=rgba+(size_t)y*w*4;for(uint32_t x=0;x<w;++x){line[3*x]=s[4*x+2];line[3*x+1]=s[4*x+1];line[3*x+2]=s[4*x];}fwrite(line.data(),1,row,f);}
    fclose(f);
}
static void capture(GLExec *e,uint64_t present,bool save_image=true,bool measure_content=false){
    if(e->capture_dir.empty())return;
    const uint64_t readback_begin=fgo_host_ticks();
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);end_pass(e,nullptr);
    /* read back through host-cached memory: the upload ring may be write-combined device memory, which the CPU reads
       at a few MB/s (a 1080p frame took 12 s that way) */
    uint32_t w=e->fb0_width,h=e->fb0_height;uint64_t bytes=(uint64_t)w*h*4;
    VkBuffer buf;Allocation mem;VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if(d->fn.CreateBuffer(d->device,&bi,nullptr,&buf)!=VK_SUCCESS)return;
    VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,buf,&req);
    if(!vk_allocate(d,POOL_BUFFER,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT),&mem,false)){
        d->fn.DestroyBuffer(d->device,buf,nullptr);return;}
    d->fn.BindBufferMemory(d->device,buf,mem.memory,mem.offset);
    tex_barrier_before_transfer(e);
    VkBufferImageCopy c{};c.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};c.imageExtent={w,h,1};
    d->fn.CmdCopyImageToBuffer(cmd,e->fb0_color->image,VK_IMAGE_LAYOUT_GENERAL,buf,1,&c);
    tex_barrier_after_transfer(e);
    if(!vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE)&&!vk_wait(d,d->serial,UINT64_MAX,nullptr)){
        const auto *pixels=(const uint8_t*)mem.mapped;
        if(measure_content){
            uint64_t hash=UINT64_C(14695981039346656037);
            for(uint64_t i=0;i<bytes;++i){hash^=pixels[i];hash*=UINT64_C(1099511628211);}
            const uint64_t now=fgo_host_ticks();
            own(e).content_records.push_back({present,now,hash,now-readback_begin,w,h});
        }
        if(save_image)write_bmp(e,pixels,w,h,present);
    }
    d->fn.DestroyBuffer(d->device,buf,nullptr);vk_free(d,mem);
}
void watch_frame(GLExec *e,uint64_t n){
    const bool save_image=n<=4||n==8||n==16||n==32||n==64||n==120||(own(e).periodic_captures&&n%300==0)||(own(e).capture_every&&n>=own(e).capture_from&&(!own(e).capture_to||n<=own(e).capture_to)&&n%own(e).capture_every==0)||
       (fgo_gl_capture_burst&&fgo_gl_capture_burst--%(fgo_gl_capture_stride?fgo_gl_capture_stride:1)==0);
    const bool measure_content=own(e).content_count&&n>=own(e).content_from&&n-own(e).content_from<own(e).content_count;
    if(save_image||measure_content)capture(e,n,save_image,measure_content);
}
void watch_submitted(GLExec *e,uint64_t n){
    Device *d=e->d;
    if(own(e).pass_census.active){PassCensus &pc=own(e).pass_census;pc.active=false;pc.pending=true;pc.serial=d->serial;pc.present=n;}
    if(dumping(e))dump_write(e);
    if(own(e).census_every&&!own(e).census.empty()){
        if(!own(e).census_file&&!e->capture_dir.empty()){own(e).census_file=fopen((e->capture_dir+"/render-census.tsv").c_str(),"wb");
            if(own(e).census_file)fputs("present\ttarget_w\ttarget_h\tlayers\tcolors\tcolor0_format\tdepth_format\tviewport\tdraw_fb\tdraws\n",own(e).census_file);}
        if(own(e).census_file){for(auto &c:own(e).census)fprintf(own(e).census_file,"%llu\t%s\t%llu\n",(unsigned long long)(e->presents+1),c.first.c_str(),(unsigned long long)c.second);fflush(own(e).census_file);}
        own(e).census.clear();}
}
void watch_presented(GLExec *e){
    Device *d=e->d;
    if(d->call_timing){extern uint64_t vk_call_ticks[5],vk_call_counts[5],vk_call_window[2][5][2];
        for(int w=0;w<2;++w)if(e->presents==own(e).call_window[w])for(int g=0;g<5;++g){vk_call_window[w][g][0]=vk_call_ticks[g];vk_call_window[w][g][1]=vk_call_counts[g];}}
}
void watch_turn(GLExec *e){
    Device *d=e->d;
    {   /* FGO_VK_PASS_CENSUS: the sampled frame's rows once it completed, then arm the next sampled frame */
        PassCensus &pc=own(e).pass_census;
        if(pc.pending&&pc.serial<=d->completed){pc.pending=false;++pc.samples;
            if(!pc.file&&!e->capture_dir.empty()){pc.file=fopen((e->capture_dir+"/pass-census.tsv").c_str(),"wb");
                if(pc.file)fputs("present\tpass\ttarget_w\ttarget_h\tlayers\tcolors\tcolor0_format\tdepth_format\tdraws\tclear_color_at_start\tclear_depth_at_start\tinvalidations_before\tcopies_before\tgpu_us\tended_by\ttarget_id\tend_detail\tvertices\ttile_w\ttile_h\tprograms\tia_vertices\tia_primitives\tvs_invocations\tclip_primitives\tfs_invocations\n",pc.file);}
            for(size_t i=0;pc.file&&i<pc.passes.size();++i){const PassCensus::Pass &p=pc.passes[i];uint64_t ts[2]={};double us=-1;
                /* program:vertices:draws:indexed:instanced:repeats:duplicates */
                std::string progs;for(uint32_t k=0;k<6&&p.prog_verts[k];++k){char b[112];snprintf(b,sizeof b,"%s%u:%llu:%u:%u:%u:%u:%u",k?",":"",p.prog[k],(unsigned long long)p.prog_verts[k],
                    p.prog_draws[k],p.prog_indexed[k],p.prog_instanced[k],p.prog_repeats[k],p.prog_dupes[k]);progs+=b;}
                uint64_t st[5];bool have_st=false;
                if(p.stats&&(p.slot&0x80000000u))have_st=d->fn.GetQueryPoolResults(d->device,pc.stats_pool,(p.slot&0x7fffffffu)/2,1,sizeof st,st,sizeof st,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS;
                char sts[128];if(have_st)snprintf(sts,sizeof sts,"%llu\t%llu\t%llu\t%llu\t%llu",(unsigned long long)st[0],(unsigned long long)st[1],(unsigned long long)st[2],(unsigned long long)st[3],(unsigned long long)st[4]);
                else snprintf(sts,sizeof sts,"-\t-\t-\t-\t-");
                if(progs.empty())progs="-";
                if((p.slot&0x80000000u)&&d->fn.GetQueryPoolResults(d->device,pc.pool,p.slot&0x7fffffffu,2,sizeof ts,ts,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS&&ts[1]>=ts[0])
                    us=(double)(ts[1]-ts[0])*d->props.limits.timestampPeriod/1e3;
                fprintf(pc.file,"%llu\t%zu\t%u\t%u\t%u\t%u\t%d\t%d\t%u\t%d\t%d\t%u\t%u\t%.1f\t%s\t%08x\t%x\t%llu\t%u\t%u\t%s\t%s\n",(unsigned long long)pc.present,i,p.w,p.h,p.layers,p.colors,p.color0,p.depth,
                        p.draws,p.clear_color?1:0,p.clear_depth?1:0,p.invalidated_before,p.copies_before,us,(p.slot&0x80000000u)&&p.ended_by?p.ended_by:"open",p.target_id,p.end_detail,(unsigned long long)p.verts,p.tile_w,p.tile_h,progs.c_str(),sts);}
            if(pc.file)fflush(pc.file);pc.passes.clear();}
        if(pc.every&&!pc.pending&&!pc.active&&pc.samples<PassCensus::MAX_SAMPLES&&(e->presents+1)%pc.every==0){
            if(!pc.pool){VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=VK_QUERY_TYPE_TIMESTAMP;qi.queryCount=2*PassCensus::MAX_PASSES;
                if(d->fn.CreateQueryPool(d->device,&qi,nullptr,&pc.pool)!=VK_SUCCESS)pc.pool=VK_NULL_HANDLE,pc.every=0;}
            if(pc.stats_wanted&&!pc.stats_pool&&d->f10.pipelineStatisticsQuery){VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=VK_QUERY_TYPE_PIPELINE_STATISTICS;qi.queryCount=PassCensus::MAX_PASSES;
                qi.pipelineStatistics=VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT|VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT|VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT|
                                      VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT|VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
                if(d->fn.CreateQueryPool(d->device,&qi,nullptr,&pc.stats_pool)!=VK_SUCCESS)pc.stats_pool=VK_NULL_HANDLE;
                fgo_log(e->log,1,pc.stats_pool?"Vulkan pass census: pipeline statistics per pass":"Vulkan pass census: pipeline statistics query pool not created");pc.stats_wanted=pc.stats_pool!=VK_NULL_HANDLE;}
            if(pc.pool){d->fn.ResetQueryPool(d->device,pc.pool,0,2*PassCensus::MAX_PASSES);if(pc.stats_pool)d->fn.ResetQueryPool(d->device,pc.stats_pool,0,PassCensus::MAX_PASSES);
                pc.active=true;pc.passes.clear();pc.invalidations=0;pc.copies=0;}}
    }
}
void watch_command(GLExec *e,const char *name,const fgo_stream_args *a){
    if(dumping(e)&&(!strncmp(name,"glVertex",8)||!strncmp(name,"glBindVertex",12)||!strncmp(name,"glBufferAddressRange",20)||!strncmp(name,"glEnableVertex",14)||!strncmp(name,"glDisableVertex",15)||
                    !strncmp(name,"glDraw",6)||!strncmp(name,"glMultiDraw",11)||!strncmp(name,"glUseProgram",12))){
        char b[256];snprintf(b,sizeof b,"call %s %llx %llx %llx %llx %llx %llx",name,(unsigned long long)a->i[0],(unsigned long long)a->i[1],(unsigned long long)a->i[2],(unsigned long long)a->i[3],(unsigned long long)a->i[4],(unsigned long long)a->i[5]);dump_note(e,b);}
}
void watch_timed(GLExec *e,const char *name){if(e->presents>=own(e).call_window[0]&&e->presents<own(e).call_window[1])own(e).call_histogram[name]++;}

/* ---------------------------------------------------------------- opening, the report, closing */
void watch_open(GLExec *e){
    e->watch=new Watch();
    /* periodic private captures (every 300 presents): off in a play session and with FGO_CAPTURE_PERIODIC=0 */
    {const char *play=getenv("FGO_PORTABLE_PLAY"),*periodic=getenv("FGO_CAPTURE_PERIODIC");
     own(e).periodic_captures=!(play&&!strcmp(play,"1"))&&!(periodic&&!strcmp(periodic,"0"));}
    {const char *c=getenv("FGO_VK_RENDER_CENSUS");long n=c?strtol(c,nullptr,10):0;own(e).census_every=n>0&&n<=100000?(uint64_t)n:0;}
    /* FGO_VK_DIAG (diagnostic only, vk_gl.h): "scissor:14,nofrag:2" */
    if(const char *c=getenv("FGO_VK_DIAG")){std::string s=c;size_t at=0;
        while(at<s.size()&&own(e).diag_count<4){size_t end=s.find(',',at);if(end==std::string::npos)end=s.size();std::string item=s.substr(at,end-at);at=end+1;
            size_t colon=item.find(':');if(colon==std::string::npos)continue;std::string m=item.substr(0,colon);const int32_t pass=atoi(item.c_str()+colon+1);
            const uint32_t mode=m=="scissor"?1:m=="nofrag"?2:m=="discard"?3:0;if(!mode||pass<0)continue;own(e).diag[own(e).diag_count].pass=pass;own(e).diag[own(e).diag_count].mode=mode;own(e).diag_count++;}
        if(own(e).diag_count)fgo_log(e->log,0,"Vulkan diagnostic FGO_VK_DIAG active: the picture is deliberately wrong in the chosen passes");}
    {const char *c=getenv("FGO_VK_PASS_CENSUS");long n=c?strtol(c,nullptr,10):0;own(e).pass_census.every=n>=2&&n<=100000?(uint64_t)n:0;
     if(own(e).pass_census.every)fgo_log(e->log,1,"Vulkan pass census: every N-th frame timed per render pass (diagnostic; the sampled frames are serialised by their timestamps)");
     const char *st=getenv("FGO_VK_PASS_STATS");own(e).pass_census.stats_wanted=own(e).pass_census.every&&st&&*st=='1';}
    {const char *every=getenv("FGO_GL_CAPTURE_EVERY"),*from=getenv("FGO_GL_CAPTURE_FROM"),*to=getenv("FGO_GL_CAPTURE_TO");
     long long ev=every?strtoll(every,nullptr,10):0,fr=from?strtoll(from,nullptr,10):0,t=to?strtoll(to,nullptr,10):0;
     own(e).capture_every=ev>=1&&ev<=100000?(uint64_t)ev:0;own(e).capture_from=fr>0?(uint64_t)fr:0;own(e).capture_to=t>0?(uint64_t)t:0;}
    {const char *count=getenv("FGO_VK_CONTENT_FRAMES"),*from=getenv("FGO_VK_CONTENT_FROM");
     const uint64_t frames=count?strtoull(count,nullptr,10):0;
     if(frames&&frames<=600){own(e).content_count=frames;own(e).content_from=from?std::max<uint64_t>(1,strtoull(from,nullptr,10)):1;
        own(e).content_records.reserve((size_t)frames);
        fgo_log(e->log,1,"Vulkan framebuffer content measurement enabled: bounded synchronous readbacks, not a performance benchmark; raw changes include TAA jitter");}}
    {const char *df=getenv("FGO_VK_DUMP_FRAME"); /* one present number or a comma-separated ascending list */
     for(const char *q=df;q&&*q;){char *end;uint64_t v=strtoull(q,&end,10);if(end==q)break;if(v)own(e).dump.frames.push_back(v);q=*end==','?end+1:end;}
     if(!own(e).dump.frames.empty()){own(e).dump.frame=own(e).dump.frames.front();own(e).dump.frames.erase(own(e).dump.frames.begin());}}
    {const char *f0=getenv("FGO_VK_CALL_TIMING_FROM"),*f1=getenv("FGO_VK_CALL_TIMING_TO");if(f0&&f1){own(e).call_window[0]=strtoull(f0,nullptr,10);own(e).call_window[1]=strtoull(f1,nullptr,10);}}
}
extern uint64_t vk_call_ticks[5],vk_call_counts[5],vk_call_tsc0,vk_call_window[2][5][2];extern int64_t vk_call_qpc0;
/* FGO_VK_CALL_TIMING window: calls by name per frame (<run>/vulkan-calls.tsv) */
static void write_call_histogram(GLExec *e){
    if(own(e).call_histogram.empty()||e->capture_dir.empty())return;const double n=(double)(own(e).call_window[1]-own(e).call_window[0]);
    std::vector<std::pair<std::string,uint64_t>> v(own(e).call_histogram.begin(),own(e).call_histogram.end());std::sort(v.begin(),v.end(),[](auto &a,auto &b){return a.second>b.second;});
    std::string path=e->capture_dir+"/vulkan-calls.tsv";if(FILE *f=fopen(path.c_str(),"wb")){fprintf(f,"call\tper_frame\n");for(auto &x:v)fprintf(f,"%s\t%.2f\n",x.first.c_str(),(double)x.second/n);fclose(f);}
}
void watch_report(GLExec *e){
    write_call_histogram(e);
    if(e->capture_dir.empty())return;
    if(!own(e).content_records.empty()){
        const std::string path=e->capture_dir+"/frame-content.tsv";
        if(FILE *content=fopen(path.c_str(),"wb")){
            fprintf(content,"present\twall_ms\trgba_fnv1a64\treadback_and_hash_ms\twidth\theight\n");
            const uint64_t origin=own(e).content_records.front().ticks;
            for(const auto &r:own(e).content_records)fprintf(content,"%llu\t%.3f\t%016llx\t%.3f\t%u\t%u\n",
                (unsigned long long)r.present,fgo_host_seconds(origin,r.ticks)*1000.0,(unsigned long long)r.hash,
                fgo_host_seconds(0,r.readback_ticks)*1000.0,r.width,r.height);
            fclose(content);
        }else gl_note(e,"content-report","could not write bounded frame-content.tsv");
    }
    char path[1200];snprintf(path,sizeof path,"%s/vulkan-runtime.json",e->capture_dir.c_str());FILE *f=fopen(path,"wb");if(!f)return;
    Device *d=e->d;uint64_t cache_hits=0,cache_misses=0;glsl_cache_stats(&cache_hits,&cache_misses);
    std::vector<float> gs=frame_times(e);std::sort(gs.begin(),gs.end());const size_t gpu_n=gs.size();
    auto gpu_q=[&](double q)->double{return gs.empty()?0.0:(double)gs[std::min(gs.size()-1,(size_t)(q*(double)gs.size()))];};
    fprintf(f,"{\"schema\":\"fgoac.vulkan-runtime/1\",\"device\":\"%s\",\"driver\":\"%s\",\"vendor\":%u,\"deviceId\":%u,\"api\":\"%u.%u.%u\",\"presentMode\":%d,\"swapchainRecreations\":%llu,\"layersLoaded\":\"%s\",\"overlayHooks\":\"%s\",",
        d->device_name.c_str(),d->driver_info.c_str(),d->props.vendorID,d->props.deviceID,VK_API_VERSION_MAJOR(d->props.apiVersion),VK_API_VERSION_MINOR(d->props.apiVersion),VK_API_VERSION_PATCH(d->props.apiVersion),
        (int)d->present_mode,(unsigned long long)d->swap_recreations,d->active_layers.c_str(),d->overlay_hooks.c_str());
    fprintf(f,"\"calls\":%llu,\"unavailable\":%llu,\"errors\":%llu,\"draws\":%llu,\"presents\":%llu,\"stagesCompiled\":%llu,\"stagesFailed\":%llu,\"programsLinked\":%llu,\"programsFailed\":%llu,",
        (unsigned long long)e->stats.calls,(unsigned long long)e->stats.unavailable,(unsigned long long)e->stats.errors,(unsigned long long)e->stats.draws,(unsigned long long)e->stats.presents,
        (unsigned long long)e->stats.stages_compiled,(unsigned long long)e->stats.stages_failed,(unsigned long long)e->stats.programs_linked,(unsigned long long)e->stats.programs_failed);
    fprintf(f,"\"pipelines\":%llu,\"descriptorSets\":%llu,\"uniformUploads\":%llu,\"uniformBytes\":%llu,\"misalignedUniformCopies\":%llu,\"negativeOneDepthDraws\":%llu,\"maskedClears\":%llu,",
        (unsigned long long)e->pipelines_created,(unsigned long long)e->descriptor_sets,(unsigned long long)e->uniform_uploads,(unsigned long long)e->uniform_bytes,
        (unsigned long long)e->misaligned_ubo_copies,(unsigned long long)e->neg_one_depth_draws,(unsigned long long)e->masked_clears);
    fprintf(f,"\"submissions\":%llu,\"barriers\":%llu,\"cpuWaits\":%llu,\"cpuWaitMs\":%.1f,\"memoryBytes\":%llu,\"memoryHighWater\":%llu,\"memoryBlocks\":%llu,\"textureUploads\":%llu,\"textureUploadBytes\":%llu,\"handles\":%zu,\"compileMs\":%.1f,\"pipelineMs\":%.1f,\"validation\":%s,\"validationErrors\":%llu,\"validationWarnings\":%llu,\"gpuFrames\":%zu,\"gpuFrameMsMedian\":%.2f,\"gpuFrameMsP95\":%.2f,\"gpuFrameMsP99\":%.2f,\"spirvCacheHits\":%llu,\"spirvCacheMisses\":%llu,\"notes\":{",
        (unsigned long long)d->submissions,(unsigned long long)d->barriers,(unsigned long long)d->waits,d->wait_ns/1e6,(unsigned long long)d->allocated_bytes,(unsigned long long)d->allocated_high_water,(unsigned long long)d->allocation_count,
        (unsigned long long)e->stats.texture_uploads,(unsigned long long)e->stats.texture_upload_bytes,(size_t)handle_count(e),e->compile_ms,e->pipeline_ms,d->validation?"true":"false",(unsigned long long)d->validation_errors,(unsigned long long)d->validation_warnings,gpu_n,gpu_q(0.5),gpu_q(0.95),gpu_q(0.99),(unsigned long long)cache_hits,(unsigned long long)cache_misses);
    if(d->call_timing){
        const double tps=(double)(__rdtsc()-vk_call_tsc0)/fgo_host_seconds((uint64_t)vk_call_qpc0,fgo_host_ticks());const double pres=e->stats.presents?(double)e->stats.presents:1.0;
        static const char *names[4]={"record","descriptors","submit","present"};
        fprintf(f,"\"driverCallMsPerFrame\":{");
        for(int g=0;g<4;++g)fprintf(f,"%s\"%s\":%.3f",g?",":"",names[g],(double)vk_call_ticks[g]/tps*1000.0/pres);
        fprintf(f,"},\"driverCallsPerFrame\":{");
        for(int g=0;g<4;++g)fprintf(f,"%s\"%s\":%.1f",g?",":"",names[g],(double)vk_call_counts[g]/pres);
        fprintf(f,"},\"executorMsPerFrame\":%.3f,",(double)vk_call_ticks[4]/tps*1000.0/pres);
        if(own(e).call_window[1]>own(e).call_window[0]&&vk_call_window[1][4][0]){const double n=(double)(own(e).call_window[1]-own(e).call_window[0]);
            fprintf(f,"\"callWindow\":{\"fromPresent\":%llu,\"toPresent\":%llu,\"msPerFrame\":{",(unsigned long long)own(e).call_window[0],(unsigned long long)own(e).call_window[1]);
            static const char *wn[5]={"record","descriptors","submit","present","executor"};
            for(int g=0;g<5;++g)fprintf(f,"%s\"%s\":%.3f",g?",":"",wn[g],(double)(vk_call_window[1][g][0]-vk_call_window[0][g][0])/tps*1000.0/n);
            fprintf(f,"},\"callsPerFrame\":{");
            for(int g=0;g<5;++g)fprintf(f,"%s\"%s\":%.1f",g?",":"",wn[g],(double)(vk_call_window[1][g][1]-vk_call_window[0][g][1])/n);
            fprintf(f,"}},");
            extern uint64_t vk_draw_stage_ticks[6];static const char *sn[6]={"setup_and_key","pipeline_lookup","dynamic_state","descriptors","vertex_buffers","index_buffer"};
            fprintf(f,"\"drawStagesMsPerFrame\":{");for(int k=0;k<6;++k)fprintf(f,"%s\"%s\":%.3f",k?",":"",sn[k],(double)vk_draw_stage_ticks[k]/tps*1000.0/n);fprintf(f,"},");}}
    bool first=true;for(auto &n:frame_notes(e)){fprintf(f,"%s\"%s\":%u",first?"":",",n.first.c_str(),n.second);first=false;}
    fprintf(f,"}}\n");fclose(f);
}
void watch_close(GLExec *e){
    if(!e->watch)return;Device *d=e->d;Watch &w=own(e);
    for(VkQueryPool p:{w.pass_census.pool,w.pass_census.stats_pool})if(p)d->fn.DestroyQueryPool(d->device,p,nullptr);
    for(FILE *f:{w.pass_census.file,w.census_file,w.texture_file})if(f)fclose(f);
    delete &w;e->watch=nullptr;
}
}
