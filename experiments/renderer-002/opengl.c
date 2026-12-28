#include "backend.h"
#include "window_win32.h"
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Owned semantic renderer. The GL payloads and context stay private. */
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 0x8A34
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_STREAM_DRAW 0x88E0
#define GL_STREAM_READ 0x88E1
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_RGBA8 0x8058
#define GL_DEPTH_COMPONENT32F 0x8CAC
#define GL_TEXTURE0 0x84C0
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 1
#define GL_ALREADY_SIGNALED 0x911A
#define GL_CONDITION_SATISFIED 0x911C
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_WAIT_FAILED 0x911D
#define GL_MAP_READ_BIT 0x0001
#define GL_MAP_WRITE_BIT 0x0002
#define GL_MAP_PERSISTENT_BIT 0x0040
#define GL_MAP_COHERENT_BIT 0x0080
#define GL_MAP_FLUSH_EXPLICIT_BIT 0x0010
#define GL_DYNAMIC_STORAGE_BIT 0x0100
#define GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT 0x00004000
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#define GL_NUM_EXTENSIONS 0x821D
#define DECL(ret,name,args) typedef ret (APIENTRY *name##_fn) args; static name##_fn name;
DECL(void,glGenBuffers,(GLsizei,GLuint *))
DECL(void,glBindBuffer,(GLenum,GLuint))
DECL(void,glBufferData,(GLenum,ptrdiff_t,const void *,GLenum))
DECL(void,glBufferSubData,(GLenum,ptrdiff_t,ptrdiff_t,const void *))
DECL(void,glGetBufferSubData,(GLenum,ptrdiff_t,ptrdiff_t,void *))
DECL(void,glBindBufferRange,(GLenum,GLuint,GLuint,ptrdiff_t,ptrdiff_t))
DECL(void,glDeleteBuffers,(GLsizei,const GLuint *))
DECL(void,glBufferStorage,(GLenum,ptrdiff_t,const void *,GLbitfield))
DECL(void *,glMapBufferRange,(GLenum,ptrdiff_t,ptrdiff_t,GLbitfield))
DECL(GLboolean,glUnmapBuffer,(GLenum))
DECL(void,glMemoryBarrier,(GLbitfield))
DECL(const GLubyte *,glGetStringi,(GLenum,GLuint))
DECL(void,glGenVertexArrays,(GLsizei,GLuint *))
DECL(void,glBindVertexArray,(GLuint))
DECL(void,glDeleteVertexArrays,(GLsizei,const GLuint *))
DECL(void,glVertexAttribPointer,(GLuint,GLint,GLenum,GLboolean,GLsizei,const void *))
DECL(void,glEnableVertexAttribArray,(GLuint))
DECL(GLuint,glCreateShader,(GLenum))
DECL(void,glShaderSource,(GLuint,GLsizei,const char *const *,const GLint *))
DECL(void,glCompileShader,(GLuint))
DECL(void,glGetShaderiv,(GLuint,GLenum,GLint *))
DECL(void,glGetShaderInfoLog,(GLuint,GLsizei,GLsizei *,char *))
DECL(void,glDeleteShader,(GLuint))
DECL(GLuint,glCreateProgram,(void))
DECL(void,glAttachShader,(GLuint,GLuint))
DECL(void,glLinkProgram,(GLuint))
DECL(void,glGetProgramiv,(GLuint,GLenum,GLint *))
DECL(void,glGetProgramInfoLog,(GLuint,GLsizei,GLsizei *,char *))
DECL(void,glDeleteProgram,(GLuint))
DECL(void,glUseProgram,(GLuint))
DECL(GLint,glGetUniformLocation,(GLuint,const char *))
DECL(void,glUniform1i,(GLint,GLint))
DECL(GLuint,glGetUniformBlockIndex,(GLuint,const char *))
DECL(void,glUniformBlockBinding,(GLuint,GLuint,GLuint))
DECL(void,glActiveTexture,(GLenum))
DECL(void,glGenSamplers,(GLsizei,GLuint *))
DECL(void,glSamplerParameteri,(GLuint,GLenum,GLint))
DECL(void,glBindSampler,(GLuint,GLuint))
DECL(void,glDeleteSamplers,(GLsizei,const GLuint *))
DECL(void,glBlendFuncSeparate,(GLenum,GLenum,GLenum,GLenum))
DECL(void,glGenFramebuffers,(GLsizei,GLuint *))
DECL(void,glBindFramebuffer,(GLenum,GLuint))
DECL(void,glFramebufferTexture2D,(GLenum,GLenum,GLenum,GLuint,GLint))
DECL(GLenum,glCheckFramebufferStatus,(GLenum))
DECL(void,glDeleteFramebuffers,(GLsizei,const GLuint *))
DECL(void,glBlitFramebuffer,(GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum))
DECL(void *,glFenceSync,(GLenum,GLbitfield))
DECL(GLenum,glClientWaitSync,(void *,GLbitfield,uint64_t))
DECL(void,glDeleteSync,(void *))
/* Optional vendor mechanism behind the portable resource address capability. */
#define GL_BUFFER_GPU_ADDRESS_NV 0x8F1D
#define GL_READ_ONLY 0x88B8
#define GL_WRITE_ONLY 0x88B9
#define GL_READ_WRITE 0x88BA
DECL(void,glFlushMappedNamedBufferRange,(GLuint,ptrdiff_t,ptrdiff_t))
DECL(void,glCopyNamedBufferSubData,(GLuint,GLuint,ptrdiff_t,ptrdiff_t,ptrdiff_t))
DECL(void,glGetNamedBufferParameterui64vNV,(GLuint,GLenum,uint64_t *))
DECL(void,glMakeNamedBufferResidentNV,(GLuint,GLenum))
DECL(void,glMakeNamedBufferNonResidentNV,(GLuint))
DECL(GLboolean,glUnmapNamedBuffer,(GLuint))
DECL(void,glCreateBuffers,(GLsizei,GLuint *))
DECL(void,glNamedBufferStorage,(GLuint,ptrdiff_t,const void *,GLbitfield))
DECL(void,glNamedBufferSubData,(GLuint,ptrdiff_t,ptrdiff_t,const void *))

typedef struct { GLuint name,depth,fbo; uint32_t width,height; } gl_texture;
typedef struct { GLuint name; } gl_sampler;
typedef struct { GLuint name;void *mapped;uint64_t bytes;uint32_t resident,explicit_flush,gpu_local; } gl_buffer;
typedef struct {
    fgo_window window; HGLRC context; HMODULE module; DWORD owner;
    fgo_device_desc desc; uint32_t surface_close_requested; GLuint vao,program,vertex,uniform,pbo[FGO_FRAME_SLOTS];
    void *fences[FGO_FRAME_SLOTS]; uint32_t ready[FGO_FRAME_SLOTS]; GLint uniform_alignment;
} gl_backend;
static PROC resolve(gl_backend *b,const char *name) {
    PROC p=wglGetProcAddress(name);
    if((uintptr_t)p<=3 || (intptr_t)p==-1) p=GetProcAddress(b->module,name);
    return p;
}
static fgo_status check(gl_backend *b,const char *operation) {
    GLenum error=glGetError(); if(!error) return FGO_OK;
    char message[256]; snprintf(message,sizeof(message),"%s: GL error 0x%x",operation,error);
    fgo_log(b->desc.diagnostics,3,message); return FGO_DRIVER_ERROR;
}
static int owner_thread(void *p) { return GetCurrentThreadId()==((gl_backend *)p)->owner; }
static fgo_status pointer_sink(void *p,fgo_pointer_sink sink,void *user) {
    gl_backend *b=p;if(!owner_thread(p))return FGO_INVALID;
    return fgo_window_set_pointer_sink(&b->window,sink,user);
}
static fgo_status input_sink(void *p,fgo_host_input_sink sink,void *user) {
    gl_backend *b=p;if(!owner_thread(p))return FGO_INVALID;
    return fgo_window_set_input_sink(&b->window,sink,user);
}
static fgo_status surface_activate(void *p) {
    gl_backend *b=p;if(!owner_thread(p))return FGO_INVALID;
    return fgo_window_activate(&b->window);
}
static fgo_status post_key(void *p,uint32_t code,uint32_t down) {
    gl_backend *b=p;if(!owner_thread(p))return FGO_INVALID;
    return fgo_window_post_key(&b->window,code,(int)down);
}
static fgo_status surface_info(void *p,fgo_surface_info *out) {
    gl_backend *b=p;if(!owner_thread(p) || !out)return FGO_INVALID;
    fgo_surface_info measured={0};measured.version=1;measured.backend=1;measured.windowed=1;
    if(b->surface_close_requested || b->window.close_requested || !IsWindow(b->window.window)){measured.close_requested=1;*out=measured;return FGO_OK;}
    RECT client;if(!GetClientRect(b->window.window,&client))return FGO_DRIVER_ERROR;
    if(client.right<=client.left || client.bottom<=client.top)return FGO_UNAVAILABLE;
    measured.client_width=(uint32_t)(client.right-client.left);measured.client_height=(uint32_t)(client.bottom-client.top);
    measured.presentable=1;*out=measured;return FGO_OK;
}
static fgo_status surface_pump(void *p,fgo_surface_info *out) {
    gl_backend *b=p;if(!owner_thread(p) || !out)return FGO_INVALID;
    uint32_t count=0;MSG message;
    while(count<128 && IsWindow(b->window.window) && PeekMessageA(&message,b->window.window,0,0,PM_REMOVE)) {
        count++;if(message.message==WM_QUIT){b->surface_close_requested=1;break;}
        TranslateMessage(&message);DispatchMessageA(&message);
    }
    fgo_status status=surface_info(p,out);if(!status)out->messages_pumped=count;return status;
}
static void yield_thread(void *p) { (void)p; SwitchToThread(); }
static void delete_resource(void *p,uint32_t kind,void *payload) {
    (void)p; if(!payload) return;
    if(kind==FGO_KIND_TEXTURE) {
        gl_texture *t=payload;
        if(t->fbo) glDeleteFramebuffers(1,&t->fbo);
        if(t->depth) glDeleteTextures(1,&t->depth);
        if(t->name) glDeleteTextures(1,&t->name);
    } else if(kind==FGO_KIND_BUFFER) {
        gl_buffer *b=payload;
        /* Retired guest buffers are deleted between guest commands on whatever context is current: named (DSA) calls,
           so no binding point of that context changes. */
        if(b->name){if(b->resident && glMakeNamedBufferNonResidentNV)glMakeNamedBufferNonResidentNV(b->name);
            if(b->mapped){if(glUnmapNamedBuffer)glUnmapNamedBuffer(b->name);else{glBindBuffer(GL_ARRAY_BUFFER,b->name);glUnmapBuffer(GL_ARRAY_BUFFER);}}
            glDeleteBuffers(1,&b->name);}
    } else if(kind==FGO_KIND_SAMPLER) {
        gl_sampler *s=payload; if(s->name) glDeleteSamplers(1,&s->name);
    }
    free(payload);
}
static int persistent_supported(void) {
    if(!glBufferStorage || !glMapBufferRange || !glUnmapBuffer || !glMemoryBarrier)return 0;
    GLint major=0,minor=0;glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
    if(major>4 || (major==4 && minor>=4))return 1;
    if(glGetStringi){GLint count=0;glGetIntegerv(GL_NUM_EXTENSIONS,&count);
        for(GLint i=0;i<count;++i){const char *ext=(const char*)glGetStringi(GL_EXTENSIONS,(GLuint)i);if(ext && !strcmp(ext,"GL_ARB_buffer_storage"))return 1;}}
    return 0;
}
static fgo_status buffer_create(void *p,const fgo_buffer_desc *desc,void **out) {
    gl_backend *b=p;if(!owner_thread(p) || !desc || !out || !desc->bytes || desc->bytes>PTRDIFF_MAX)return FGO_INVALID;
    *out=NULL;
    if(!desc->cpu_visible){
        /* GPU-local storage for an object the client never maps (the image's own creator asked for no map bit): updated
           only through glNamedBufferSubData / copies, which the driver orders against the commands already issued, so the
           driver may keep it in video memory. Direct-state calls only: no binding point of the guest's context changes. */
        if(!glCreateBuffers){glCreateBuffers=(glCreateBuffers_fn)resolve(b,"glCreateBuffers");glNamedBufferStorage=(glNamedBufferStorage_fn)resolve(b,"glNamedBufferStorage");
            glNamedBufferSubData=(glNamedBufferSubData_fn)resolve(b,"glNamedBufferSubData");}
        if(!glCreateBuffers || !glNamedBufferStorage || !glNamedBufferSubData)return FGO_UNAVAILABLE;
        gl_buffer *local=calloc(1,sizeof *local);if(!local)return FGO_UNAVAILABLE;
        glCreateBuffers(1,&local->name);glNamedBufferStorage(local->name,(ptrdiff_t)desc->bytes,NULL,GL_DYNAMIC_STORAGE_BIT);
        fgo_status status=check(b,"GPU-local buffer storage");
        if(status){delete_resource(p,FGO_KIND_BUFFER,local);return status;}
        local->bytes=desc->bytes;local->gpu_local=1;*out=local;return FGO_OK;
    }
    if(!persistent_supported()){fgo_log(b->desc.diagnostics,2,"Actual coherent persistent GL buffer storage unavailable");return FGO_UNAVAILABLE;}
    gl_buffer *buffer=calloc(1,sizeof *buffer);if(!buffer)return FGO_UNAVAILABLE;
    glGenBuffers(1,&buffer->name);glBindBuffer(GL_ARRAY_BUFFER,buffer->name);
    /* Write-only persistent mapping published by explicit flushes: what the image itself asks for (it maps with
       WRITE|FLUSH_EXPLICIT|PERSISTENT and flushes the ranges it wrote). A coherent, readable mapping of every buffer
       obliges the driver to keep the client's view current with the GPU's writes. FGO_GL_BUFFER_COHERENT=1 selects it. */
    static int coherent=-1;
    if(coherent<0){const char *e=getenv("FGO_GL_BUFFER_COHERENT");coherent=e&&*e&&*e!='0';
        if(!coherent){glFlushMappedNamedBufferRange=(glFlushMappedNamedBufferRange_fn)resolve(b,"glFlushMappedNamedBufferRange");if(!glFlushMappedNamedBufferRange)coherent=1;}}
    const GLbitfield flags=coherent?(GLbitfield)(GL_MAP_READ_BIT|GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT|GL_MAP_COHERENT_BIT):(GLbitfield)(GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT|GL_DYNAMIC_STORAGE_BIT);
    const GLbitfield access=coherent?flags:(GLbitfield)(GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT|GL_MAP_FLUSH_EXPLICIT_BIT);
    buffer->explicit_flush=!coherent;
    glBufferStorage(GL_ARRAY_BUFFER,(ptrdiff_t)desc->bytes,NULL,flags);
    fgo_status status=check(b,"persistent buffer storage");
    if(!status){buffer->mapped=glMapBufferRange(GL_ARRAY_BUFFER,0,(ptrdiff_t)desc->bytes,access);status=check(b,"coherent persistent buffer mapping");if(!status && !buffer->mapped)status=FGO_DRIVER_ERROR;}
    if(status){delete_resource(p,FGO_KIND_BUFFER,buffer);return status;}
    buffer->bytes=desc->bytes;*out=buffer;return FGO_OK;
}
static fgo_status buffer_map(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out) {
    gl_buffer *b=payload;if(!owner_thread(p) || !b || !out || !bytes || offset>b->bytes || bytes>b->bytes-offset)return FGO_INVALID;
    if(b->gpu_local)return FGO_UNAVAILABLE;   /* never mapped */
    *out=(uint8_t*)b->mapped+offset;return FGO_OK;
}
static fgo_status buffer_flush(void *p,void *payload,uint64_t offset,uint64_t bytes) {
    gl_buffer *buffer=payload;if(!owner_thread(p) || !buffer || !bytes || offset>buffer->bytes || bytes>buffer->bytes-offset)return FGO_INVALID;
    glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);return check(p,"coherent persistent buffer visibility");
}
/* Publishing CLIENT writes into a coherent persistent mapping. GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT orders the other
   direction (server writes becoming visible to client reads), so it stays on the read-back path; it is not needed here
   and on the NVIDIA driver it, together with the glGetError of check(), makes the calling thread wait for the driver's
   command queue and the GPU (measured 0.7 ms per call, 65 ms per battle frame). What the GPU needs from the CPU is that
   the stores have left the CPU's write-combining buffers before the commands that read them: an sfence.
   FGO_GL_BUFFER_BARRIER=1 restores the barrier+error check on every publication. */
static int publish_with_barrier(void){static int mode=-1;if(mode<0){const char *e=getenv("FGO_GL_BUFFER_BARRIER");mode=e&&*e&&*e!='0';}return mode;}
static fgo_status buffer_publish(void *p,void *payload,uint64_t offset,uint64_t bytes) {
    gl_buffer *buffer=payload;if(!owner_thread(p) || !buffer || !bytes || offset>buffer->bytes || bytes>buffer->bytes-offset)return FGO_INVALID;
    if(buffer->gpu_local)return FGO_OK;          /* nothing mapped to publish */
    if(publish_with_barrier()){glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);return check(p,"coherent persistent buffer visibility");}
    __builtin_ia32_sfence();
    if(buffer->explicit_flush)glFlushMappedNamedBufferRange(buffer->name,(ptrdiff_t)offset,(ptrdiff_t)bytes);
    return FGO_OK;
}
static fgo_status buffer_read(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes) {
    gl_buffer *buffer=payload;if(!owner_thread(p) || !buffer || !out || !bytes || offset>buffer->bytes || bytes>buffer->bytes-offset)return FGO_INVALID;
    fgo_status status=buffer_flush(p,payload,offset,bytes);if(status)return status;
    glBindBuffer(GL_ARRAY_BUFFER,buffer->name);glGetBufferSubData(GL_ARRAY_BUFFER,(ptrdiff_t)offset,(ptrdiff_t)bytes,out);
    return check(p,"driver buffer readback");
}
static fgo_status buffer_write(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes) {
    gl_buffer *buffer=payload;
    if(buffer && buffer->gpu_local){
        if(!owner_thread(p) || !in || !bytes || offset>buffer->bytes || bytes>buffer->bytes-offset)return FGO_INVALID;
        glNamedBufferSubData(buffer->name,(ptrdiff_t)offset,(ptrdiff_t)bytes,in);return FGO_OK;
    }
    void *mapped=NULL;fgo_status status=buffer_map(p,payload,offset,bytes,&mapped);if(status)return status;
    memcpy(mapped,in,(size_t)bytes);return buffer_publish(p,payload,offset,bytes);
}
/* Guest glCopyNamedBufferSubData: executed by the GPU in command order, as the image's own driver would. The staging
   alternative (read back + write) is a full GPU->CPU synchronisation: measured 0.7 ms per call on a battle frame.
   FGO_GL_BUFFER_COPY_STAGING=1 keeps the staging path for comparison. */
static fgo_status buffer_copy(void *p,void *source,uint64_t source_offset,void *target,uint64_t target_offset,uint64_t bytes) {
    gl_backend *b=p;gl_buffer *from=source,*to=target;
    if(!owner_thread(p) || !from || !to || !bytes || source_offset>from->bytes || bytes>from->bytes-source_offset || target_offset>to->bytes || bytes>to->bytes-target_offset)return FGO_INVALID;
    static int staging=-1;if(staging<0){const char *e=getenv("FGO_GL_BUFFER_COPY_STAGING");staging=e&&*e&&*e!='0';}
    if(staging)return FGO_UNAVAILABLE;
    if(!glCopyNamedBufferSubData){glCopyNamedBufferSubData=(glCopyNamedBufferSubData_fn)resolve(b,"glCopyNamedBufferSubData");if(!glCopyNamedBufferSubData)return FGO_UNAVAILABLE;}
    __builtin_ia32_sfence(); /* client stores into the source mapping must be out of the write-combining buffers before the GPU reads them */
    glCopyNamedBufferSubData(from->name,to->name,(ptrdiff_t)source_offset,(ptrdiff_t)target_offset,(ptrdiff_t)bytes);
    return FGO_OK;
}
static fgo_status buffer_address(void *p,void *payload,uint64_t *out) {
    gl_buffer *buffer=payload;if(!owner_thread(p) || !buffer || !out)return FGO_INVALID;
    if(!glGetNamedBufferParameterui64vNV || !glMakeNamedBufferResidentNV || !glMakeNamedBufferNonResidentNV)return FGO_UNAVAILABLE;
    uint64_t address=0;glGetNamedBufferParameterui64vNV(buffer->name,GL_BUFFER_GPU_ADDRESS_NV,&address);
    fgo_status status=check(p,"native buffer GPU address query");if(status)return status;
    *out=address;return FGO_OK;
}
static fgo_status buffer_resident(void *p,void *payload,uint32_t access) {
    gl_buffer *buffer=payload;if(!owner_thread(p) || !buffer)return FGO_INVALID;
    if(!glMakeNamedBufferResidentNV || !glMakeNamedBufferNonResidentNV)return FGO_UNAVAILABLE;
    if(buffer->resident && access!=buffer->resident){glMakeNamedBufferNonResidentNV(buffer->name);buffer->resident=0;}
    if(access && !buffer->resident){glMakeNamedBufferResidentNV(buffer->name,access==FGO_RESIDENT_READ?GL_READ_ONLY:access==FGO_RESIDENT_WRITE?GL_WRITE_ONLY:GL_READ_WRITE);buffer->resident=access;}
    return check(p,"native buffer residency");
}
uint32_t fgo_gl2_buffer_name(void *payload){return payload?((gl_buffer *)payload)->name:0;}
void fgo_gl2_native(void *backend,HDC *dc,HGLRC *context,HMODULE *module,fgo_diagnostics *log,uint32_t *width,uint32_t *height) {
    gl_backend *b=backend;*dc=b->window.dc;*context=b->context;*module=b->module;*log=b->desc.diagnostics;*width=b->desc.width;*height=b->desc.height;
}
static fgo_status texture(void *p,const fgo_texture_desc *desc,void **out) {
    gl_backend *b=p;
    if(!owner_thread(p) || desc->format!=FGO_FORMAT_RGBA8_UNORM || !desc->width || !desc->height || desc->width>4096 || desc->height>4096) return FGO_INVALID;
    gl_texture *t=calloc(1,sizeof(*t)); if(!t) return FGO_UNAVAILABLE;
    t->width=desc->width; t->height=desc->height;
    glGenTextures(1,&t->name); glBindTexture(GL_TEXTURE_2D,t->name);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT,1);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,t->width,t->height,0,GL_RGBA,GL_UNSIGNED_BYTE,desc->rgba);
    if(desc->render_target) {
        glGenTextures(1,&t->depth); glBindTexture(GL_TEXTURE_2D,t->depth);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT32F,t->width,t->height,0,GL_DEPTH_COMPONENT,GL_FLOAT,NULL);
        glGenFramebuffers(1,&t->fbo); glBindFramebuffer(GL_FRAMEBUFFER,t->fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,t->name,0);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,t->depth,0);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) {delete_resource(p,FGO_KIND_TEXTURE,t);return FGO_DRIVER_ERROR;}
    }
    fgo_status status=check(b,"allocate semantic texture/target");
    if(status) {delete_resource(p,FGO_KIND_TEXTURE,t);return status;}
    *out=t;return FGO_OK;
}
static fgo_status sampler(void *p,const fgo_sampler_desc *desc,void **out) {
    gl_backend *b=p;
    if(!owner_thread(p) || desc->wrap!=FGO_WRAP_CLAMP || (desc->filter!=FGO_FILTER_NEAREST && desc->filter!=FGO_FILTER_LINEAR)) return FGO_INVALID;
    gl_sampler *s=calloc(1,sizeof(*s)); if(!s) return FGO_UNAVAILABLE;
    glGenSamplers(1,&s->name); GLint filter=desc->filter==FGO_FILTER_LINEAR?GL_LINEAR:GL_NEAREST;
    glSamplerParameteri(s->name,GL_TEXTURE_MIN_FILTER,filter);glSamplerParameteri(s->name,GL_TEXTURE_MAG_FILTER,filter);
    glSamplerParameteri(s->name,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glSamplerParameteri(s->name,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    fgo_status status=check(b,"allocate sampler");if(status){delete_resource(p,FGO_KIND_SAMPLER,s);return status;}*out=s;return FGO_OK;
}
static GLuint compile(gl_backend *b,GLenum stage,const char *source) {
    GLuint shader=glCreateShader(stage);glShaderSource(shader,1,&source,NULL);glCompileShader(shader);
    GLint ok=0;glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if(!ok){char message[2048];glGetShaderInfoLog(shader,sizeof(message),NULL,message);fgo_log(b->desc.diagnostics,3,message);glDeleteShader(shader);return 0;}return shader;
}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *vertex,uint64_t vertex_bytes,const uint8_t *uniform,uint64_t uniform_bytes) {
    gl_backend *b=p;
    if(!owner_thread(p) || slot>=FGO_FRAME_SLOTS || b->fences[slot] || vertex_bytes>b->desc.vertex_segment_bytes || uniform_bytes>b->desc.uniform_segment_bytes) return FGO_INVALID;
    glBindBuffer(GL_ARRAY_BUFFER,b->vertex);
    if(vertex_bytes)glBufferSubData(GL_ARRAY_BUFFER,(ptrdiff_t)(slot*b->desc.vertex_segment_bytes),(ptrdiff_t)vertex_bytes,vertex);
    glBindBuffer(GL_UNIFORM_BUFFER,b->uniform);
    if(uniform_bytes)glBufferSubData(GL_UNIFORM_BUFFER,(ptrdiff_t)(slot*b->desc.uniform_segment_bytes),(ptrdiff_t)uniform_bytes,uniform);
    return check(b,"upload completed-slot arena ranges");
}
static fgo_status submit(void *p,const fgo_frame_packet *packet) {
    gl_backend *b=p;uint32_t slot=packet->slot;
    if(!owner_thread(p) || slot>=FGO_FRAME_SLOTS || b->fences[slot] || !packet->pass_count || packet->pass_count>FGO_MAX_PASSES || packet->draw_count>FGO_MAX_DRAWS)return FGO_INVALID;
    glDisable(GL_DITHER);glUseProgram(b->program);glBindVertexArray(b->vao);glBindBuffer(GL_ARRAY_BUFFER,b->vertex);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b->vertex);
    for(uint32_t i=0;i<packet->pass_count;i++) {
        const fgo_backend_pass *pass=&packet->passes[i];gl_texture *target=pass->target;
        if(!target || !target->fbo || pass->first_draw>packet->draw_count || pass->draw_count>packet->draw_count-pass->first_draw)return FGO_INVALID;
        glBindFramebuffer(GL_FRAMEBUFFER,target->fbo);glViewport(0,0,target->width,target->height);
        glDepthMask(GL_TRUE);glClearDepth(pass->pass.clear_depth);glClearColor(pass->pass.clear_rgba[0],pass->pass.clear_rgba[1],pass->pass.clear_rgba[2],pass->pass.clear_rgba[3]);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        for(uint32_t j=0;j<pass->draw_count;j++) {
            const fgo_backend_draw *item=&packet->draws[pass->first_draw+j];const fgo_draw *draw=&item->draw;
            gl_texture *t=item->texture;gl_sampler *s=item->sampler;
            if(!t || !s || draw->stream_count!=3 || draw->instance_count!=1 || draw->primitive!=FGO_PRIMITIVE_TRIANGLES || draw->index_format!=FGO_FORMAT_INDEX_U16 || draw->index_count>INT32_MAX || draw->uniform.length<16 || draw->uniform.offset%(uint64_t)b->uniform_alignment)return FGO_INVALID;
            if(draw->blend){glEnable(GL_BLEND);glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);}else glDisable(GL_BLEND);
            if(draw->depth_test)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);glDepthFunc(GL_LEQUAL);glDepthMask(draw->depth_write?GL_TRUE:GL_FALSE);
            if(draw->cull_back)glEnable(GL_CULL_FACE);else glDisable(GL_CULL_FACE);glCullFace(GL_BACK);glFrontFace(GL_CCW);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,draw->vertices[0].stride,(const void *)(uintptr_t)draw->vertices[0].offset);
            glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,draw->vertices[1].stride,(const void *)(uintptr_t)draw->vertices[1].offset);
            glVertexAttribPointer(2,4,GL_UNSIGNED_BYTE,GL_TRUE,draw->vertices[2].stride,(const void *)(uintptr_t)draw->vertices[2].offset);
            glBindBufferRange(GL_UNIFORM_BUFFER,0,b->uniform,(ptrdiff_t)draw->uniform.offset,16);
            glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,t->name);glBindSampler(0,s->name);
            /* Uploaded row zero is UV zero; rendered targets use public top-first UVs. */
            glUniform1i(glGetUniformLocation(b->program,"targetImage"),t->fbo?1:0);
            glDrawElements(GL_TRIANGLES,draw->index_count,GL_UNSIGNED_SHORT,(const void *)(uintptr_t)(draw->indices.offset+(uint64_t)draw->first_index*2));
        }
    }
    gl_texture *last=packet->passes[packet->pass_count-1].target;
    if(last->width!=b->desc.width || last->height!=b->desc.height)return FGO_INVALID;
    glBindFramebuffer(GL_READ_FRAMEBUFFER,last->fbo);glBindBuffer(GL_PIXEL_PACK_BUFFER,b->pbo[slot]);glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,last->width,last->height,GL_RGBA,GL_UNSIGNED_BYTE,NULL);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);glBlitFramebuffer(0,0,last->width,last->height,0,0,b->desc.width,b->desc.height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    b->fences[slot]=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);b->ready[slot]=0;
    if(!b->fences[slot] || !SwapBuffers(b->window.dc))return FGO_DRIVER_ERROR;
    fgo_window_pump();return check(b,"submit readback/fence/present");
}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result) {
    gl_backend *b=p;if(!owner_thread(p)||slot>=FGO_FRAME_SLOTS)return FGO_INVALID;
    if(!b->fences[slot] || b->ready[slot]){*result=FGO_POLL_READY;return FGO_OK;}
    GLenum status=glClientWaitSync(b->fences[slot],GL_SYNC_FLUSH_COMMANDS_BIT,0);
    if(status==GL_TIMEOUT_EXPIRED){*result=FGO_POLL_PENDING;return FGO_OK;}
    if(status!=GL_ALREADY_SIGNALED && status!=GL_CONDITION_SATISFIED){fgo_log(b->desc.diagnostics,3,"GL zero-timeout fence poll failed; frame is not marked complete");return FGO_DRIVER_ERROR;}
    b->ready[slot]=1;*result=FGO_POLL_READY;return check(b,"poll frame fence");
}
static fgo_status capture(void *p,uint32_t slot,uint8_t *rgba,uint64_t bytes) {
    gl_backend *b=p;uint64_t needed=(uint64_t)b->desc.width*b->desc.height*4;
    if(!owner_thread(p)||slot>=FGO_FRAME_SLOTS || !b->fences[slot] || !b->ready[slot] || bytes!=needed)return FGO_INVALID;
    glBindBuffer(GL_PIXEL_PACK_BUFFER,b->pbo[slot]);glGetBufferSubData(GL_PIXEL_PACK_BUFFER,0,(ptrdiff_t)bytes,rgba);glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    size_t row=(size_t)b->desc.width*4;
    for(uint32_t y=0;y<b->desc.height/2;y++)for(size_t x=0;x<row;x++){size_t a=(size_t)y*row+x,c=(size_t)(b->desc.height-1-y)*row+x;uint8_t temp=rgba[a];rgba[a]=rgba[c];rgba[c]=temp;}
    glDeleteSync(b->fences[slot]);b->fences[slot]=NULL;b->ready[slot]=0;return check(b,"capture completed slot PBO");
}
static void destroy(void *p) {
    gl_backend *b=p;if(!b)return;
    if(b->context){
        wglMakeCurrent(b->window.dc,b->context);
        for(uint32_t i=0;i<FGO_FRAME_SLOTS;i++){if(b->fences[i]&&glDeleteSync)glDeleteSync(b->fences[i]);if(b->pbo[i]&&glDeleteBuffers)glDeleteBuffers(1,&b->pbo[i]);}
        if(b->program&&glDeleteProgram)glDeleteProgram(b->program);
        if(b->vertex&&glDeleteBuffers)glDeleteBuffers(1,&b->vertex);
        if(b->uniform&&glDeleteBuffers)glDeleteBuffers(1,&b->uniform);
        if(b->vao&&glDeleteVertexArrays)glDeleteVertexArrays(1,&b->vao);
        wglMakeCurrent(NULL,NULL);wglDeleteContext(b->context);
    }
    fgo_window_destroy(&b->window);if(b->module)FreeLibrary(b->module);free(b);
}
static fgo_status wait_idle(void *p) {
    gl_backend *b=p;if(!owner_thread(p))return FGO_INVALID;
    /* Shutdown/failure recovery only. Normal frame reuse polls zero-timeout fences. */
    glFinish();return check(b,"shutdown wait idle");
}
fgo_status fgo_gl2_create(const fgo_device_desc *desc,void **out,fgo_semantic_ops *ops) {
    if(!desc || !out || !ops || !desc->width || !desc->height || desc->width>4096 || desc->height>4096 || !desc->vertex_segment_bytes || !desc->uniform_segment_bytes || desc->vertex_segment_bytes>PTRDIFF_MAX/3 || desc->uniform_segment_bytes>PTRDIFF_MAX/3)return FGO_INVALID;
    gl_backend *b=calloc(1,sizeof(*b));if(!b)return FGO_UNAVAILABLE;b->desc=*desc;b->owner=GetCurrentThreadId();
    if(!fgo_window_create(&b->window,desc->width,desc->height,"Owned renderer-002 OpenGL")){destroy(b);return FGO_UNAVAILABLE;}
    PIXELFORMATDESCRIPTOR pfd={0};pfd.nSize=sizeof(pfd);pfd.nVersion=1;pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;pfd.cAlphaBits=8;
    int format=ChoosePixelFormat(b->window.dc,&pfd);if(!format||!SetPixelFormat(b->window.dc,format,&pfd)){destroy(b);return FGO_DRIVER_ERROR;}
    b->module=LoadLibraryExW(L"opengl32.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);b->context=wglCreateContext(b->window.dc);
    if(!b->module||!b->context||!wglMakeCurrent(b->window.dc,b->context)){destroy(b);return FGO_DRIVER_ERROR;}
    typedef HGLRC (WINAPI *create_fn)(HDC,HGLRC,const int *);create_fn create=(create_fn)resolve(b,"wglCreateContextAttribsARB");
    const int attrs[]={0x2091,3,0x2092,3,0x9126,1,0};HGLRC modern=create?create(b->window.dc,NULL,attrs):NULL;
    if(!modern){fgo_log(desc->diagnostics,3,"GL3.3 core context unavailable");destroy(b);return FGO_UNAVAILABLE;}
    wglMakeCurrent(NULL,NULL);wglDeleteContext(b->context);b->context=modern;if(!wglMakeCurrent(b->window.dc,b->context)){destroy(b);return FGO_DRIVER_ERROR;}
#define LOAD(name) name=(name##_fn)resolve(b,#name);if(!name){fgo_log(desc->diagnostics,3,"Missing " #name);destroy(b);return FGO_UNAVAILABLE;}
    LOAD(glGenBuffers) LOAD(glBindBuffer) LOAD(glBufferData) LOAD(glBufferSubData) LOAD(glGetBufferSubData) LOAD(glBindBufferRange) LOAD(glDeleteBuffers)
    /* Optional capability: existing arena/draw regressions keep their GL3.3
       requirement. Persistent-buffer creation checks support independently. */
    glBufferStorage=(glBufferStorage_fn)resolve(b,"glBufferStorage");glMapBufferRange=(glMapBufferRange_fn)resolve(b,"glMapBufferRange");
    glUnmapBuffer=(glUnmapBuffer_fn)resolve(b,"glUnmapBuffer");glMemoryBarrier=(glMemoryBarrier_fn)resolve(b,"glMemoryBarrier");glGetStringi=(glGetStringi_fn)resolve(b,"glGetStringi");
    glGetNamedBufferParameterui64vNV=(glGetNamedBufferParameterui64vNV_fn)resolve(b,"glGetNamedBufferParameterui64vNV");
    glMakeNamedBufferResidentNV=(glMakeNamedBufferResidentNV_fn)resolve(b,"glMakeNamedBufferResidentNV");glMakeNamedBufferNonResidentNV=(glMakeNamedBufferNonResidentNV_fn)resolve(b,"glMakeNamedBufferNonResidentNV");
    glUnmapNamedBuffer=(glUnmapNamedBuffer_fn)resolve(b,"glUnmapNamedBuffer");
    LOAD(glGenVertexArrays) LOAD(glBindVertexArray) LOAD(glDeleteVertexArrays) LOAD(glVertexAttribPointer) LOAD(glEnableVertexAttribArray)
    LOAD(glCreateShader) LOAD(glShaderSource) LOAD(glCompileShader) LOAD(glGetShaderiv) LOAD(glGetShaderInfoLog) LOAD(glDeleteShader)
    LOAD(glCreateProgram) LOAD(glAttachShader) LOAD(glLinkProgram) LOAD(glGetProgramiv) LOAD(glGetProgramInfoLog) LOAD(glDeleteProgram) LOAD(glUseProgram)
    LOAD(glGetUniformLocation) LOAD(glUniform1i) LOAD(glGetUniformBlockIndex) LOAD(glUniformBlockBinding) LOAD(glActiveTexture)
    LOAD(glGenSamplers) LOAD(glSamplerParameteri) LOAD(glBindSampler) LOAD(glDeleteSamplers) LOAD(glBlendFuncSeparate)
    LOAD(glGenFramebuffers) LOAD(glBindFramebuffer) LOAD(glFramebufferTexture2D) LOAD(glCheckFramebufferStatus) LOAD(glDeleteFramebuffers) LOAD(glBlitFramebuffer)
    LOAD(glFenceSync) LOAD(glClientWaitSync) LOAD(glDeleteSync)
#undef LOAD
    char message[1024];snprintf(message,sizeof(message),"GL vendor=%s renderer=%s version=%s; Renderer-002 explicit ranges/PBO/fences",glGetString(GL_VENDOR),glGetString(GL_RENDERER),glGetString(GL_VERSION));fgo_log(desc->diagnostics,0,message);
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&b->uniform_alignment);
    if(b->uniform_alignment<=0 || desc->uniform_segment_bytes%(uint64_t)b->uniform_alignment){fgo_log(desc->diagnostics,3,"Uniform segment size violates driver UBO offset alignment");destroy(b);return FGO_UNAVAILABLE;}
    const char *vs="#version 330 core\nlayout(location=0) in vec3 pos;layout(location=1) in vec2 uv;layout(location=2) in vec4 rgba;out vec2 texuv;out vec4 vertexColor;void main(){gl_Position=vec4(pos.xy,pos.z*2.0-1.0,1.0);texuv=uv;vertexColor=rgba;}";
    const char *fs="#version 330 core\nin vec2 texuv;in vec4 vertexColor;uniform sampler2D image;uniform int targetImage;layout(std140) uniform Tint{vec4 tint;};layout(location=0) out vec4 color;void main(){vec2 uv=targetImage!=0?vec2(texuv.x,1.0-texuv.y):texuv;color=texture(image,uv)*vertexColor*tint;}";
    GLuint v=compile(b,GL_VERTEX_SHADER,vs),f=compile(b,GL_FRAGMENT_SHADER,fs);
    if(!v||!f){if(v)glDeleteShader(v);if(f)glDeleteShader(f);destroy(b);return FGO_DRIVER_ERROR;}
    b->program=glCreateProgram();glAttachShader(b->program,v);glAttachShader(b->program,f);glLinkProgram(b->program);glDeleteShader(v);glDeleteShader(f);
    GLint linked=0;glGetProgramiv(b->program,GL_LINK_STATUS,&linked);if(!linked){char log[2048];glGetProgramInfoLog(b->program,sizeof(log),NULL,log);fgo_log(desc->diagnostics,3,log);destroy(b);return FGO_DRIVER_ERROR;}
    glUseProgram(b->program);glUniform1i(glGetUniformLocation(b->program,"image"),0);glUniformBlockBinding(b->program,glGetUniformBlockIndex(b->program,"Tint"),0);
    glGenVertexArrays(1,&b->vao);glBindVertexArray(b->vao);for(GLuint i=0;i<3;i++)glEnableVertexAttribArray(i);
    glGenBuffers(1,&b->vertex);glBindBuffer(GL_ARRAY_BUFFER,b->vertex);glBufferData(GL_ARRAY_BUFFER,(ptrdiff_t)(3*desc->vertex_segment_bytes),NULL,GL_STREAM_DRAW);
    glGenBuffers(1,&b->uniform);glBindBuffer(GL_UNIFORM_BUFFER,b->uniform);glBufferData(GL_UNIFORM_BUFFER,(ptrdiff_t)(3*desc->uniform_segment_bytes),NULL,GL_STREAM_DRAW);
    glGenBuffers(FGO_FRAME_SLOTS,b->pbo);for(uint32_t i=0;i<FGO_FRAME_SLOTS;i++){glBindBuffer(GL_PIXEL_PACK_BUFFER,b->pbo[i]);glBufferData(GL_PIXEL_PACK_BUFFER,(ptrdiff_t)((uint64_t)desc->width*desc->height*4),NULL,GL_STREAM_READ);}glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    fgo_status status=check(b,"initialize three arena segments and readback slots");if(status){destroy(b);return status;}
    *ops=(fgo_semantic_ops){owner_thread,yield_thread,texture,sampler,delete_resource,upload,submit,poll,capture,wait_idle,destroy,surface_info,surface_pump,buffer_create,buffer_map,buffer_read,buffer_write,buffer_publish,buffer_address,buffer_resident,fgo_gl2_stream_open,pointer_sink,buffer_copy,input_sink,surface_activate,post_key};*out=b;return FGO_OK;
}
