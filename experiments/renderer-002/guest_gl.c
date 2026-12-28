/* Native executor of the guest command stream on the owned OpenGL device.
 *
 * The translated image speaks a late-bound OpenGL 4.5 vocabulary with a few vendor
 * extensions. Where the host driver has that vocabulary, this executor issues each
 * guest command to the driver as it is, on an owned compatibility context that
 * shares objects with the device context. Buffers are the exception: they are the
 * device's own portable resources (IDs, mapping, lifetime, addresses), so buffer
 * IDs in commands are translated to the device's objects here and buffer-object
 * commands never reach this file (the guest bridge serves them through graphics.h).
 *
 * Nothing here synthesizes a result: a name the driver does not export is reported
 * UNAVAILABLE, and driver errors are counted and logged.
 */
#include "backend.h"
#include "window_win32.h"
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Opt-in frame profiler counters (FGO_PERF=1, see perf_probe.h in the boot executor); TSC ticks, owner thread only. */
int fgo_perf_enabled;
/* Set by a runtime that paces presents itself: the guest's swap-interval request is then kept from the driver
   (interval 0), because the display's refresh rate is not the game's time base. */
int fgo_frame_pacing;
uint64_t fgo_perf_gl_thunk_ticks,fgo_perf_gl_calls,fgo_perf_gl_draws,fgo_perf_gl_present_ticks,fgo_perf_gl_swap_ticks,fgo_perf_gl_capture_ticks;
uint64_t fgo_perf_gl_lookup_ticks,fgo_perf_gl_error_ticks,fgo_perf_gl_stream_ticks,fgo_perf_gl_error_drains;
#define GUEST_GL_NAMES 512
typedef struct { char name[56]; PROC fn,alt; uint32_t buffer_args,kind,form; uint64_t perf_ticks,perf_calls,perf_ticks_seen,perf_calls_seen,perf_max; } gl_name;
enum { K_PLAIN=0,K_DRAW,K_SHADER_STATUS,K_PROGRAM_STATUS,K_CREATE_TEXTURE,K_CREATE_SAMPLER,K_CREATE_TARGET,K_ADDRESS_RANGE,K_COMPILE,K_LINK,K_GETERROR };
/* Equivalent forms (see stream_call): the same command expressed through another entry point of the same driver. */
enum { F_NONE=0,F_MULTI_SINGLE,F_VAO0_ENABLE,F_VAO0_DISABLE,F_BIND_VAO };
typedef struct {
    fgo_device *device; void *backend; fgo_diagnostics log;
    HDC dc; HGLRC device_context,context; HMODULE module; DWORD owner;
    gl_name names[GUEST_GL_NAMES]; uint32_t name_count;
    uint16_t name_hash[2048]; /* open-addressed: index+1 into names, FNV-1a of the name */
    uint32_t unchecked_calls; int check_every_call;
    uint64_t capture_every,capture_from,capture_to; /* FGO_GL_CAPTURE_EVERY / _FROM / _TO: denser private captures over a range of presents */
    int periodic_captures;
    int equivalent_forms; uint32_t bound_vao; uint64_t forms_used[3]; /* FGO_GL_EQUIVALENT_FORMS (default 1); the vertex array object bound on this context */ /* the every-300th-present evidence capture; off in play sessions (FGO_PORTABLE_PLAY=1), see stream_open */
    fgo_stream_stats stats; uint32_t logged_errors;
    uint32_t width,height; char capture_dir[1024]; uint8_t *pixels;
    /* FGO_GPU_TIMING=1: owned timestamp queries at every present (see gpu_timing_present). */
    int gpu_timing; uint32_t gpu_query[8]; int64_t gpu_submit[8]; uint8_t gpu_pending[8]; uint32_t gpu_next,gpu_read;
    int64_t gpu_last_end;
} guest_gl;
/* GPU timing of presents (opt-in, owner thread). For each present: the GL clock when the frame's last command was
   submitted (glGetInteger64v GL_TIMESTAMP) and the GPU time at which it executed (a GL_TIMESTAMP query issued just before
   SwapBuffers). latency = executed - submitted: small when the GPU keeps up, one frame or more when frames queue up
   behind the GPU. interval = time between two consecutive frames' end on the GPU. Results are read only when available
   (never waited for); a full ring skips the frame. Core OpenGL 3.3 (ARB_timer_query), the same on every vendor. */
typedef struct { uint64_t frames,skipped; double latency_ms_sum,latency_ms_max,interval_ms_sum; uint64_t latency_over_16ms; } fgo_gl_gpu_timing_stats;
static fgo_gl_gpu_timing_stats gpu_timing_stats;
typedef void (APIENTRY *gen_queries_fn)(GLsizei,GLuint *);
typedef void (APIENTRY *query_counter_fn)(GLuint,GLenum);
typedef void (APIENTRY *get_query_iv_fn)(GLuint,GLenum,GLint *);
typedef void (APIENTRY *get_query_ui64v_fn)(GLuint,GLenum,uint64_t *);
typedef void (APIENTRY *get_integer64v_fn)(GLenum,int64_t *);
static gen_queries_fn gpu_gen_queries;static query_counter_fn gpu_query_counter;static get_query_iv_fn gpu_get_query_iv;
static get_query_ui64v_fn gpu_get_query_ui64v;static get_integer64v_fn gpu_get_integer64v;
/* Totals since the stream opened; frames == 0 when timing is off. */
void fgo_gl_gpu_timing(uint64_t *frames,uint64_t *skipped,uint64_t *over_16ms,double *latency_ms_sum,double *latency_ms_max,double *interval_ms_sum){
    const fgo_gl_gpu_timing_stats s=gpu_timing_stats;*frames=s.frames;*skipped=s.skipped;*over_16ms=s.latency_over_16ms;
    *latency_ms_sum=s.latency_ms_sum;*latency_ms_max=s.latency_ms_max;*interval_ms_sum=s.interval_ms_sum;}

/* fn(rcx,rdx,r8,r9,stack...) with the guest's vector registers 0..3 loaded as well,
   so one call shape serves every signature (integer, pointer or float in any slot). */
uint64_t fgo_guest_gl_thunk(PROC fn,const fgo_stream_args *args);
__asm__(
    ".att_syntax prefix\n"
    ".text\n"
    ".globl fgo_guest_gl_thunk\n"
    "fgo_guest_gl_thunk:\n"
    "    pushq %rbp\n"
    "    movq %rsp,%rbp\n"
    "    pushq %rsi\n"
    "    pushq %rdi\n"
    "    subq $0x80,%rsp\n"            /* 0x20 home + 12 stack arguments; keeps 16-byte alignment */
    "    movq %rcx,%rax\n"
    "    movq %rdx,%r10\n"
    "    leaq 0x20(%r10),%rsi\n"       /* args->i[4] */
    "    leaq 0x20(%rsp),%rdi\n"
    "    movq $12,%rcx\n"
    "    rep movsq\n"
    "    movq 0x80(%r10),%xmm0\n"      /* args->x[0..3] */
    "    movq 0x88(%r10),%xmm1\n"
    "    movq 0x90(%r10),%xmm2\n"
    "    movq 0x98(%r10),%xmm3\n"
    "    movq 0x00(%r10),%rcx\n"
    "    movq 0x08(%r10),%rdx\n"
    "    movq 0x10(%r10),%r8\n"
    "    movq 0x18(%r10),%r9\n"
    "    callq *%rax\n"
    "    addq $0x80,%rsp\n"
    "    popq %rdi\n"
    "    popq %rsi\n"
    "    popq %rbp\n"
    "    retq\n"
    ".intel_syntax noprefix\n");

static const struct { const char *name; uint32_t buffer_args,kind; } known[]={
    {"glBindBufferRange",1u<<2,K_PLAIN},{"glBindBufferBase",1u<<2,K_PLAIN},{"glBindBuffer",1u<<1,K_PLAIN},
    {"glVertexArrayVertexBuffer",1u<<2,K_PLAIN},{"glVertexArrayElementBuffer",1u<<1,K_PLAIN},
    {"glTextureBuffer",1u<<2,K_PLAIN},{"glTextureBufferRange",1u<<2,K_PLAIN},
    {"glDrawArrays",0,K_DRAW},{"glDrawArraysInstanced",0,K_DRAW},{"glDrawElements",0,K_DRAW},{"glDrawElementsInstanced",0,K_DRAW},
    {"glDrawElementsBaseVertex",0,K_DRAW},{"glDrawElementsInstancedBaseVertex",0,K_DRAW},{"glDrawRangeElements",0,K_DRAW},
    {"glMultiDrawElementsBaseVertex",0,K_DRAW},{"glMultiDrawArrays",0,K_DRAW},{"glMultiDrawElements",0,K_DRAW},{"glDispatchCompute",0,K_DRAW},
    {"glGetShaderiv",0,K_SHADER_STATUS},{"glGetProgramiv",0,K_PROGRAM_STATUS},{"glCompileShader",0,K_COMPILE},{"glLinkProgram",0,K_LINK},
    {"glCreateTextures",0,K_CREATE_TEXTURE},{"glGenTextures",0,K_CREATE_TEXTURE},{"glGenSamplers",0,K_CREATE_SAMPLER},{"glCreateSamplers",0,K_CREATE_SAMPLER},
    {"glGetError",0,K_GETERROR},{"glCreateFramebuffers",0,K_CREATE_TARGET},{"glGenFramebuffers",0,K_CREATE_TARGET},{"glBufferAddressRangeNV",0,K_ADDRESS_RANGE}};
/* Buffer objects are served by the portable device, never by the stream. */
static const char *const device_owned[]={"glCreateBuffers","glGenBuffers","glDeleteBuffers","glNamedBufferStorage","glNamedBufferData","glBufferStorage","glBufferData",
    "glMapBufferRange","glMapNamedBufferRange","glMapBuffer","glMapNamedBuffer","glUnmapBuffer","glUnmapNamedBuffer","glFlushMappedNamedBufferRange","glFlushMappedBufferRange",
    "glNamedBufferSubData","glBufferSubData","glCopyNamedBufferSubData","glGetNamedBufferParameterui64vNV","glMakeNamedBufferResidentNV","glMakeNamedBufferNonResidentNV",
    "glGetBufferParameterui64vNV","glMakeBufferResidentNV","glMakeBufferNonResidentNV"};

#include "guest_gl_dump.inc"
static int owner_thread(guest_gl *g){return g && GetCurrentThreadId()==g->owner;}
static PROC resolve(guest_gl *g,const char *name){PROC p=wglGetProcAddress(name);if((uintptr_t)p<=3 || (intptr_t)p==-1)p=GetProcAddress(g->module,name);return p;}
/* Equivalent forms. Measured on the battle stream: with the driver's threaded optimisation
   these three entry points cost 7-13 us per call (the application thread waits for the driver's thread), every other
   command 0.02-0.05 us. Each is replaced only where the OpenGL specification makes the two forms the same command:
   * glMultiDrawElementsBaseVertex with drawcount 1 is, by definition, one glDrawElementsBaseVertex(mode, count[0], type,
     indices[0], basevertex[0]); gl_DrawIDARB is 0 in both (ARB_shader_draw_parameters). Larger batches are left as they are.
   * glEnableVertexArrayAttrib / glDisableVertexArrayAttrib on vertex array object 0 while 0 is the bound vertex array
     object are glEnableVertexAttribArray / glDisableVertexAttribArray (the non-DSA forms act on the bound object).
   The bound object is tracked from the guest's glBindVertexArray on this context (the executor binds none itself); with
   another object bound the original command is issued. FGO_GL_EQUIVALENT_FORMS=0 issues every command as it came. */
static const struct { const char *name; uint32_t form; const char *alt; } forms[]={
    {"glMultiDrawElementsBaseVertex",F_MULTI_SINGLE,"glDrawElementsBaseVertex"},
    {"glEnableVertexArrayAttrib",F_VAO0_ENABLE,"glEnableVertexAttribArray"},{"glDisableVertexArrayAttrib",F_VAO0_DISABLE,"glDisableVertexAttribArray"},
    {"glBindVertexArray",F_BIND_VAO,NULL}};
static uint32_t name_hash(const char *name){uint32_t h=2166136261u;for(;*name;++name){h^=(uint8_t)*name;h*=16777619u;}return h;}
static gl_name *lookup(guest_gl *g,const char *name) {
    /* Every guest GL call lands here (tens of thousands per frame): hashed, not a linear strcmp scan. */
    const uint32_t hash=name_hash(name);uint32_t slot=hash&2047;
    for(;g->name_hash[slot];slot=(slot+1)&2047){gl_name *candidate=&g->names[g->name_hash[slot]-1];if(!strcmp(candidate->name,name))return candidate;}
    if(g->name_count==GUEST_GL_NAMES || strlen(name)>=sizeof g->names[0].name)return NULL;
    gl_name *n=&g->names[g->name_count];memset(n,0,sizeof *n);snprintf(n->name,sizeof n->name,"%s",name);
    g->name_hash[slot]=(uint16_t)(g->name_count+1);
    for(size_t i=0;i<sizeof device_owned/sizeof *device_owned;++i)if(!strcmp(device_owned[i],name)){g->name_count++;return n;} /* fn stays NULL */
    PROC p=wglGetProcAddress(name);
    if((uintptr_t)p<=3 || (intptr_t)p==-1)p=GetProcAddress(g->module,name);
    n->fn=p;
    for(size_t i=0;i<sizeof known/sizeof *known;++i)if(!strcmp(known[i].name,name)){n->buffer_args=known[i].buffer_args;n->kind=known[i].kind;}
    for(size_t i=0;i<sizeof forms/sizeof *forms;++i)if(!strcmp(forms[i].name,name)){n->form=forms[i].form;n->alt=forms[i].alt?resolve(g,forms[i].alt):NULL;
        if(forms[i].alt&&!n->alt)n->form=F_NONE;}
    g->name_count++;return n;
}
/* Drains and counts the driver's error flags. With FGO_GL_ERROR_EVERY_CALL=1 this runs after every call and the logged
   call index is exact; otherwise it is batched and `name` is the call that triggered the drain. */
static void drain_errors(guest_gl *g,const char *name) {
    const uint64_t t0=fgo_perf_enabled?__builtin_ia32_rdtsc():0;
    g->unchecked_calls=0;
    GLenum error=glGetError();
    if(error){
        g->stats.errors++;
        if(g->logged_errors<64){char message[160];snprintf(message,sizeof message,"guest stream %s: driver error 0x%x (call %llu%s)",name,error,(unsigned long long)g->stats.calls,g->check_every_call?"":", batched drain");fgo_log(g->log,2,message);g->logged_errors++;}
        while(glGetError()){}
    }
    if(fgo_perf_enabled){fgo_perf_gl_error_ticks+=__builtin_ia32_rdtsc()-t0;++fgo_perf_gl_error_drains;}
}
static fgo_status stream_call(void *self,const char *name,const fgo_stream_args *in,uint64_t *result) {
    guest_gl *g=self;if(!owner_thread(g) || !name || !in || !result)return FGO_INVALID;
    const uint64_t perf0=fgo_perf_enabled?__builtin_ia32_rdtsc():0;
    gl_name *n=lookup(g,name);
    if(fgo_perf_enabled)fgo_perf_gl_lookup_ticks+=__builtin_ia32_rdtsc()-perf0;
    if(!n || !n->fn){g->stats.unavailable++;return FGO_UNAVAILABLE;}
    /* The driver's error flags are drained out of the guest's sight after its commands (the image has never been
       shown a driver error by this executor). Draining after every single call costs a driver round trip per call;
       the same drain done in batches is invisible to the guest as long as it also happens before the guest's own
       glGetError is forwarded, at every present, and at the latest every 2048 calls (each drain is a round trip to
       the driver's own thread: at 256 it was 95 round trips and 1.3 ms per battle frame). */
    if(n->kind==K_GETERROR && g->unchecked_calls)drain_errors(g,name);
    fgo_stream_args args=*in;
    if(fgo_frame_pacing && name[0]=='w' && !strcmp(name,"wglSwapIntervalEXT"))args.i[0]=0;
    /* diagnostics (FGO_SHADER_REPLACE_DIR, as in the Vulkan executor): <dir>/<type>_<fnv1a>.glsl replaces that source */
    static char *replaced_source;static const char *replaced_ptr;
    if(name[2]=='S'&&!strcmp(name,"glShaderSource")&&getenv("FGO_SHADER_REPLACE_DIR")){
        uint64_t h=0xcbf29ce484222325ULL;int32_t cnt=(int32_t)args.i[1];const char *const *strs=(const char *const *)(uintptr_t)args.i[2];const int32_t *lens=(const int32_t *)(uintptr_t)args.i[3];
        for(int32_t k=0;k<cnt;++k){if(!strs||!strs[k])continue;size_t l=lens&&lens[k]>=0?(size_t)lens[k]:strlen(strs[k]);for(size_t q=0;q<l;++q){h^=(uint8_t)strs[k][q];h*=0x100000001b3ULL;}}
        typedef void (APIENTRY *iv_fn)(GLuint,GLenum,GLint *);static iv_fn shader_iv;if(!shader_iv)shader_iv=(iv_fn)wglGetProcAddress("glGetShaderiv");
        GLint type=0;if(shader_iv)shader_iv((GLuint)args.i[0],0x8B4F,&type);
        char path[1200];snprintf(path,sizeof path,"%s/%04x_%016llx.glsl",getenv("FGO_SHADER_REPLACE_DIR"),(unsigned)type,(unsigned long long)h);
        FILE *rf=fopen(path,"rb");
        if(rf){fseek(rf,0,SEEK_END);long sz=ftell(rf);fseek(rf,0,SEEK_SET);free(replaced_source);replaced_source=malloc((size_t)sz+1);
            if(replaced_source){size_t got=fread(replaced_source,1,(size_t)sz,rf);replaced_source[got]=0;replaced_ptr=replaced_source;args.i[1]=1;args.i[2]=(uint64_t)(uintptr_t)&replaced_ptr;args.i[3]=0;
                char m[1300];snprintf(m,sizeof m,"guest stream: shader source %s replaced (diagnostics)",path);fgo_log(g->log,1,m);}
            fclose(rf);}}
    if(n->buffer_args)for(uint32_t bit=0;bit<16;++bit)if(n->buffer_args&(1u<<bit)){
        uint32_t id=(uint32_t)args.i[bit];if(!id)continue;
        uint32_t native=fgo_gl2_buffer_name(fgo_device_payload(g->device,id,FGO_KIND_BUFFER));
        if(!native)return FGO_INVALID;
        args.i[bit]=native;
    }
    PROC fn=n->fn;const fgo_stream_args *issue=&args;fgo_stream_args alternate;
    if(n->form&&g->equivalent_forms)switch(n->form){
    case F_MULTI_SINGLE:
        if(args.i[4]==1&&args.i[1]&&args.i[3]&&args.i[5]){alternate=args;alternate.i[1]=(uint64_t)(int64_t)*(const int32_t *)(uintptr_t)args.i[1];
            alternate.i[3]=(uint64_t)*(const uintptr_t *)(uintptr_t)args.i[3];alternate.i[4]=(uint64_t)(int64_t)*(const int32_t *)(uintptr_t)args.i[5];
            fn=n->alt;issue=&alternate;g->forms_used[0]++;}
        break;
    case F_VAO0_ENABLE: case F_VAO0_DISABLE:
        if((uint32_t)args.i[0]==0&&g->bound_vao==0){alternate=args;alternate.i[0]=args.i[1];fn=n->alt;issue=&alternate;g->forms_used[n->form==F_VAO0_ENABLE?1:2]++;}
        break;
    default:break;
    }
    if(fgo_perf_enabled){uint64_t t0=__builtin_ia32_rdtsc();*result=fgo_guest_gl_thunk(fn,issue);t0=__builtin_ia32_rdtsc()-t0;fgo_perf_gl_thunk_ticks+=t0;++fgo_perf_gl_calls;if(n->kind==K_DRAW)++fgo_perf_gl_draws;
        n->perf_ticks+=t0;++n->perf_calls;if(t0>n->perf_max)n->perf_max=t0;}
    else *result=fgo_guest_gl_thunk(fn,issue);
    if(n->form==F_BIND_VAO)g->bound_vao=(uint32_t)args.i[0];
    if(gd_frame){gd_device=g->device;gd_on_call(name,in,n->kind==K_DRAW,g->stats.presents);}
    g->stats.calls++;
    switch(n->kind){
    case K_DRAW:g->stats.draws++;break;
    case K_COMPILE:g->stats.stages_submitted++;break;
    case K_LINK:g->stats.programs_submitted++;break;
    case K_SHADER_STATUS:if((uint32_t)args.i[1]==0x8B81 && args.i[2]){if(*(const int *)(uintptr_t)args.i[2])g->stats.stages_compiled++;else g->stats.stages_failed++;}break;
    case K_PROGRAM_STATUS:if((uint32_t)args.i[1]==0x8B82 && args.i[2]){if(*(const int *)(uintptr_t)args.i[2])g->stats.programs_linked++;else g->stats.programs_failed++;}break;
    case K_CREATE_TEXTURE:g->stats.textures+=(uint32_t)args.i[strcmp(name,"glCreateTextures")?0:1];break;
    case K_CREATE_SAMPLER:g->stats.samplers+=(uint32_t)args.i[0];break;
    case K_CREATE_TARGET:g->stats.targets+=(uint32_t)args.i[0];break;
    case K_ADDRESS_RANGE:if(args.i[2])g->stats.ranges_bound++;else g->stats.ranges_cleared++;break;
    default:break;
    }
    if(fgo_perf_enabled)fgo_perf_gl_stream_ticks+=__builtin_ia32_rdtsc()-perf0;
    if(g->check_every_call || n->kind==K_GETERROR || ++g->unchecked_calls>=2048)drain_errors(g,name);
    return FGO_OK;
}
/* Saves the back buffer that is about to be shown: evidence of what the guest's
   own commands drew. 24-bit BMP, bottom-up as read. Private run output. */
static void capture_frame(guest_gl *g,uint64_t present) {
    if(!g->capture_dir[0] || !g->pixels)return;
    typedef void (APIENTRY *bind_fn)(GLenum,GLuint);bind_fn bind=(bind_fn)wglGetProcAddress("glBindFramebuffer");
    GLint previous=0;glGetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */,&previous);
    if(bind)bind(0x8CA8,0);
    glReadBuffer(GL_BACK);glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,(GLsizei)g->width,(GLsizei)g->height,0x80E0 /* BGR */,GL_UNSIGNED_BYTE,g->pixels);
    if(bind)bind(0x8CA8,(GLuint)previous);
    while(glGetError()){}
    char path[1200];snprintf(path,sizeof path,"%s/present_%06llu.bmp",g->capture_dir,(unsigned long long)present);
    FILE *f=fopen(path,"wb");if(!f)return;
    uint32_t row=(g->width*3+3)&~3u,size=54+row*g->height;uint8_t header[54]={'B','M'};
    memcpy(header+2,&size,4);header[10]=54;header[14]=40;memcpy(header+18,&g->width,4);memcpy(header+22,&g->height,4);header[26]=1;header[28]=24;
    fwrite(header,1,54,f);uint8_t pad[3]={0};
    for(uint32_t y=0;y<g->height;++y){fwrite(g->pixels+(size_t)y*g->width*3,1,(size_t)g->width*3,f);fwrite(pad,1,row-g->width*3,f);}
    fclose(f);
}
/* Validation only: a consumer may ask for private captures of the next presents (every stride-th of the next burst). */
unsigned fgo_gl_capture_burst,fgo_gl_capture_stride;
enum { GPU_TIMESTAMP=0x8e28, GPU_QUERY_RESULT=0x8866, GPU_QUERY_RESULT_AVAILABLE=0x8867 };
static void gpu_timing_collect(guest_gl *g){
    while(g->gpu_pending[g->gpu_read]){
        const uint32_t i=g->gpu_read;GLint ready=0;gpu_get_query_iv(g->gpu_query[i],GPU_QUERY_RESULT_AVAILABLE,&ready);if(!ready)break;
        uint64_t end=0;gpu_get_query_ui64v(g->gpu_query[i],GPU_QUERY_RESULT,&end);
        const double latency=(double)((int64_t)end-g->gpu_submit[i])/1e6;
        gpu_timing_stats.frames++;gpu_timing_stats.latency_ms_sum+=latency;if(latency>gpu_timing_stats.latency_ms_max)gpu_timing_stats.latency_ms_max=latency;
        if(latency>16.667)gpu_timing_stats.latency_over_16ms++;
        if(g->gpu_last_end)gpu_timing_stats.interval_ms_sum+=(double)((int64_t)end-g->gpu_last_end)/1e6;
        g->gpu_last_end=(int64_t)end;g->gpu_pending[i]=0;g->gpu_read=(i+1)%8;
    }
}
static void gpu_timing_present(guest_gl *g){
    gpu_timing_collect(g);
    const uint32_t i=g->gpu_next;
    if(g->gpu_pending[i]){gpu_timing_stats.skipped++;g->gpu_last_end=0;return;}
    gpu_get_integer64v(GPU_TIMESTAMP,&g->gpu_submit[i]);gpu_query_counter(g->gpu_query[i],GPU_TIMESTAMP);
    g->gpu_pending[i]=1;g->gpu_next=(i+1)%8;
}
static fgo_status stream_present(void *self) {
    guest_gl *g=self;if(!owner_thread(g))return FGO_INVALID;
    if(g->gpu_timing)gpu_timing_present(g);
    if(gd_frame)gd_on_present(g->stats.presents);
    uint64_t n=g->stats.presents+1;
    if(g->unchecked_calls)drain_errors(g,"present");
    uint64_t t0=fgo_perf_enabled?__builtin_ia32_rdtsc():0;
    if(n<=4 || n==8 || n==16 || n==32 || n==64 || n==120 || (g->periodic_captures && n%300==0) || (g->capture_every && n>=g->capture_from && (!g->capture_to || n<=g->capture_to) && n%g->capture_every==0) ||
       (fgo_gl_capture_burst && fgo_gl_capture_burst--%(fgo_gl_capture_stride?fgo_gl_capture_stride:1)==0))capture_frame(g,n);
    uint64_t t1=fgo_perf_enabled?__builtin_ia32_rdtsc():0;
    if(!SwapBuffers(g->dc))return FGO_DRIVER_ERROR;
    if(fgo_perf_enabled){fgo_perf_gl_capture_ticks+=t1-t0;fgo_perf_gl_swap_ticks+=__builtin_ia32_rdtsc()-t1;}
    g->stats.presents++;fgo_window_pump();return FGO_OK;
}
/* FGO_PERF: time spent inside the driver per guest GL command since the previous call, largest first. */
static guest_gl *perf_stream;
void fgo_perf_gl_dump(const char *path,double tick_ms,unsigned frames) {
    guest_gl *g=perf_stream;if(!g || !path || !frames)return;
    FILE *f=fopen(path,"w");if(!f)return;
    fprintf(f,"# driver time per guest GL command over the last %u frames\n# name\tcalls_per_frame\tms_per_frame\tus_per_call\tmax_ms\n",frames);
    for(;;){
        gl_name *best=NULL;uint64_t most=0;
        for(uint32_t i=0;i<g->name_count;++i){uint64_t d=g->names[i].perf_ticks-g->names[i].perf_ticks_seen;if(d>most){most=d;best=&g->names[i];}}
        if(!best)break;
        uint64_t calls=best->perf_calls-best->perf_calls_seen;
        fprintf(f,"%s\t%.1f\t%.3f\t%.2f\t%.3f\n",best->name,(double)calls/frames,most*tick_ms/frames,calls?most*tick_ms*1000.0/calls:0.0,best->perf_max*tick_ms);
        best->perf_ticks_seen=best->perf_ticks;best->perf_calls_seen=best->perf_calls;best->perf_max=0;
    }
    fclose(f);
}
static fgo_status stream_stats(void *self,fgo_stream_stats *out){guest_gl *g=self;if(!owner_thread(g) || !out)return FGO_INVALID;*out=g->stats;return FGO_OK;}
/* Retirement point for objects the guest deleted. OpenGL itself keeps a deleted object's storage until the commands
   already issued that use it have executed (glDeleteBuffers is legal at any time and only removes the name; a mapped
   buffer is unmapped by its deletion), so every present issued so far is "finished with" as far as deletion goes. This is
   the API's rule, the same on every vendor's driver; a backend without such a rule must report fence completion. */
static fgo_status stream_completed(void *self,uint64_t *presents){guest_gl *g=self;if(!owner_thread(g) || !presents)return FGO_INVALID;*presents=g->stats.presents;return FGO_OK;}
static fgo_status stream_close(void *self) {
    guest_gl *g=self;if(!owner_thread(g))return FGO_INVALID;
    {char message[200];snprintf(message,sizeof message,"guest stream: equivalent forms %s: %llu single draws, %llu / %llu attribute enables / disables on the bound object 0",
        g->equivalent_forms?"on":"off",(unsigned long long)g->forms_used[0],(unsigned long long)g->forms_used[1],(unsigned long long)g->forms_used[2]);fgo_log(g->log,0,message);}
    glFinish();
    if(!wglMakeCurrent(g->dc,g->device_context))return FGO_DRIVER_ERROR;
    if(g->context)wglDeleteContext(g->context);
    if(perf_stream==g)perf_stream=NULL;
    free(g->pixels);free(g);return FGO_OK;
}
fgo_status fgo_gl2_stream_open(void *backend,fgo_device *device,const char *protocol,const char *capture_dir,fgo_stream_ops *ops,void **self) {
    if(!backend || !device || !protocol || !ops || !self)return FGO_INVALID;
    if(strcmp(protocol,"guest-gl45"))return FGO_UNAVAILABLE;
    guest_gl *g=calloc(1,sizeof *g);if(!g)return FGO_UNAVAILABLE;
    g->device=device;g->backend=backend;g->owner=GetCurrentThreadId();
    {const char *each=getenv("FGO_GL_ERROR_EVERY_CALL");g->check_every_call=each&&*each&&*each!='0';}
    {const char *every=getenv("FGO_GL_CAPTURE_EVERY"),*from=getenv("FGO_GL_CAPTURE_FROM");long long e=every?strtoll(every,NULL,10):0,f=from?strtoll(from,NULL,10):0;
     g->capture_every=e>=2&&e<=100000?(uint64_t)e:0;g->capture_from=f>0?(uint64_t)f:0;
     const char *to=getenv("FGO_GL_CAPTURE_TO");long long last=to?strtoll(to,NULL,10):0;g->capture_to=last>0?(uint64_t)last:0;}
    /* A capture reads the back buffer back synchronously (the CPU waits for the GPU to finish the frame) and writes a 6 MiB
       file on the render thread: a visible hitch every 5 s and about 4 GiB per hour of play. Play sessions keep the start-up
       captures (presents 1..120) and any capture asked for explicitly; test replays keep the periodic evidence. */
    {const char *play=getenv("FGO_PORTABLE_PLAY");g->periodic_captures=!(play&&!strcmp(play,"1"));}
    {const char *forms_env=getenv("FGO_GL_EQUIVALENT_FORMS");g->equivalent_forms=!(forms_env&&!strcmp(forms_env,"0"));}
    fgo_gl2_native(backend,&g->dc,&g->device_context,&g->module,&g->log,&g->width,&g->height);
    typedef HGLRC (WINAPI *create_fn)(HDC,HGLRC,const int *);create_fn create=(create_fn)wglGetProcAddress("wglCreateContextAttribsARB");
    /* Highest compatibility profile the driver has, sharing objects with the device context. */
    const int attrs[]={0x9126,2,0};
    g->context=create?create(g->dc,g->device_context,attrs):NULL;
    if(!g->context || !wglMakeCurrent(g->dc,g->context)){
        fgo_log(g->log,2,"guest stream: shared compatibility context unavailable");
        if(g->context)wglDeleteContext(g->context);wglMakeCurrent(g->dc,g->device_context);free(g);return FGO_UNAVAILABLE;
    }
    char message[512];snprintf(message,sizeof message,"guest stream: native executor on %s / %s",(const char *)glGetString(GL_RENDERER),(const char *)glGetString(GL_VERSION));fgo_log(g->log,0,message);
    {const char *t=getenv("FGO_GPU_TIMING");
     if(t&&*t=='1'){
        gpu_gen_queries=(gen_queries_fn)wglGetProcAddress("glGenQueries");gpu_query_counter=(query_counter_fn)wglGetProcAddress("glQueryCounter");
        gpu_get_query_iv=(get_query_iv_fn)wglGetProcAddress("glGetQueryObjectiv");gpu_get_query_ui64v=(get_query_ui64v_fn)wglGetProcAddress("glGetQueryObjectui64v");
        gpu_get_integer64v=(get_integer64v_fn)wglGetProcAddress("glGetInteger64v");
        if(gpu_gen_queries&&gpu_query_counter&&gpu_get_query_iv&&gpu_get_query_ui64v&&gpu_get_integer64v){gpu_gen_queries(8,g->gpu_query);g->gpu_timing=1;
            fgo_log(g->log,0,"guest stream: GPU timing of presents on (FGO_GPU_TIMING=1)");}
        else fgo_log(g->log,1,"guest stream: FGO_GPU_TIMING requested but timer queries are unavailable");}}
    if(capture_dir && strlen(capture_dir)<sizeof g->capture_dir){snprintf(g->capture_dir,sizeof g->capture_dir,"%s",capture_dir);g->pixels=malloc((size_t)g->width*g->height*3);}
    perf_stream=g;
    if(capture_dir)snprintf(gd_capture_dir,sizeof gd_capture_dir,"%s",capture_dir);gd_init();
    *ops=(fgo_stream_ops){stream_call,stream_present,stream_stats,stream_close,stream_completed};*self=g;return FGO_OK;
}
