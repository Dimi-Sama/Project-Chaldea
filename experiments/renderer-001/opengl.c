#include "backend.h"
#include "window_win32.h"
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
/* Private desktop GL reference implementation. No NVIDIA state is used here:
   this baseline tests the host-neutral seam, not the game's entire capability set. */
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_RGBA8 0x8058
#define GL_TEXTURE0 0x84C0
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 1
#define GL_ALREADY_SIGNALED 0x911A
#define GL_CONDITION_SATISFIED 0x911C
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_WAIT_FAILED 0x911D
#define DECL(ret, name, params) typedef ret (APIENTRY *name##_fn) params; static name##_fn name;
DECL(void, glGenBuffers, (GLsizei, GLuint *))
DECL(void, glBindBuffer, (GLenum, GLuint))
DECL(void, glBufferData, (GLenum, ptrdiff_t, const void *, GLenum))
DECL(void, glDeleteBuffers, (GLsizei, const GLuint *))
DECL(void, glGenVertexArrays, (GLsizei, GLuint *))
DECL(void, glBindVertexArray, (GLuint))
DECL(void, glDeleteVertexArrays, (GLsizei, const GLuint *))
DECL(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *))
DECL(void, glEnableVertexAttribArray, (GLuint))
DECL(GLuint, glCreateShader, (GLenum))
DECL(void, glShaderSource, (GLuint, GLsizei, const char *const *, const GLint *))
DECL(void, glCompileShader, (GLuint))
DECL(void, glGetShaderiv, (GLuint, GLenum, GLint *))
DECL(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *))
DECL(void, glDeleteShader, (GLuint))
DECL(GLuint, glCreateProgram, (void))
DECL(void, glAttachShader, (GLuint, GLuint))
DECL(void, glLinkProgram, (GLuint))
DECL(void, glGetProgramiv, (GLuint, GLenum, GLint *))
DECL(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *))
DECL(void, glDeleteProgram, (GLuint))
DECL(void, glUseProgram, (GLuint))
DECL(GLint, glGetUniformLocation, (GLuint, const char *))
DECL(void, glUniform1i, (GLint, GLint))
DECL(void, glActiveTexture, (GLenum))
DECL(void, glGenFramebuffers, (GLsizei, GLuint *))
DECL(void, glBindFramebuffer, (GLenum, GLuint))
DECL(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))
DECL(GLenum, glCheckFramebufferStatus, (GLenum))
DECL(void, glDeleteFramebuffers, (GLsizei, const GLuint *))
DECL(void, glBlitFramebuffer, (GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum))
DECL(void *, glFenceSync, (GLenum, GLbitfield))
DECL(GLenum, glClientWaitSync, (void *, GLbitfield, uint64_t))
DECL(void, glDeleteSync, (void *))
typedef struct { GLuint name; uint32_t kind, usage, max_index; uint64_t bytes; } gl_resource;
typedef struct {
    fgo_window window; HGLRC context; HMODULE module; fgo_diagnostics log;
    uint32_t width, height, count; gl_resource resources[32];
    GLuint vao, framebuffer, color; void *fence; int drawn, synchronized;
} gl_backend;
static PROC resolve(gl_backend *b, const char *name) {
    PROC p = wglGetProcAddress(name);
    if ((uintptr_t)p <= 3 || (intptr_t)p == -1) p = GetProcAddress(b->module, name);
    return p;
}
static fgo_status check(gl_backend *b, const char *operation) {
    GLenum e = glGetError();
    if (!e) return FGO_OK;
    char message[256]; snprintf(message,sizeof(message),"%s: GL error 0x%x",operation,e);
    fgo_log(b->log,3,message); return FGO_DRIVER_ERROR;
}
static gl_resource *resource(gl_backend *b, fgo_resource id, uint32_t kind) {
    return id && id <= b->count && b->resources[id-1].kind == kind ? &b->resources[id-1] : NULL;
}
static fgo_status buffer(void *p, uint32_t usage, const void *data, uint64_t bytes, fgo_resource *out) {
    gl_backend *b = p; if (b->count == 32 || bytes > PTRDIFF_MAX) return FGO_INVALID;
    gl_resource r = {0}; r.kind = 1; r.usage = usage; r.bytes = bytes;
    if (bytes % (usage == FGO_BUFFER_VERTEX ? sizeof(fgo_vertex) : sizeof(uint16_t))) return FGO_INVALID;
    if (usage == FGO_BUFFER_INDEX_U16) for (uint64_t i=0;i<bytes/2;i++) {
        uint16_t index; memcpy(&index,(const uint8_t *)data+i*2,2);
        if (index > r.max_index) r.max_index = index;
    }
    glGenBuffers(1,&r.name);
    GLenum target = usage == FGO_BUFFER_VERTEX ? GL_ARRAY_BUFFER : GL_ELEMENT_ARRAY_BUFFER;
    glBindBuffer(target,r.name); glBufferData(target,(ptrdiff_t)bytes,data,GL_STATIC_DRAW);
    fgo_status s = check(b,"allocate buffer");
    if (s) { glDeleteBuffers(1,&r.name); return s; }
    b->resources[b->count++] = r; *out = b->count; return FGO_OK;
}
static fgo_status texture(void *p, const fgo_image *image, fgo_resource *out) {
    gl_backend *b = p; if (b->count == 32 || image->width > 4096 || image->height > 4096) return FGO_INVALID;
    gl_resource r = {0}; r.kind = 2;
    glGenTextures(1,&r.name); glBindTexture(GL_TEXTURE_2D,r.name);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,image->width,image->height,0,GL_RGBA,GL_UNSIGNED_BYTE,image->rgba);
    fgo_status s = check(b,"allocate RGBA8 texture");
    if (s) { glDeleteTextures(1,&r.name); return s; }
    b->resources[b->count++] = r; *out = b->count; return FGO_OK;
}
static GLuint compile(gl_backend *b, GLenum stage, const char *source) {
    GLuint s = glCreateShader(stage); glShaderSource(s,1,&source,NULL); glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s,sizeof(log),NULL,log); fgo_log(b->log,3,log); glDeleteShader(s); return 0; }
    return s;
}
static fgo_status shader(void *p, uint32_t kind, fgo_resource *out) {
    gl_backend *b = p; (void)kind; if (b->count == 32) return FGO_INVALID;
    const char *vs = "#version 330 core\nlayout(location=0) in vec2 pos; layout(location=1) in vec2 uv; out vec2 texuv; void main(){ gl_Position=vec4(pos,0,1);texuv=uv;}";
    const char *fs = "#version 330 core\nin vec2 texuv; uniform sampler2D image; layout(location=0) out vec4 color; void main(){color=texture(image,texuv);}";
    GLuint v = compile(b,GL_VERTEX_SHADER,vs), f = compile(b,GL_FRAGMENT_SHADER,fs);
    if (!v || !f) { if(v) glDeleteShader(v); if(f) glDeleteShader(f); return FGO_DRIVER_ERROR; }
    gl_resource r = {0}; r.kind = 3; r.name = glCreateProgram();
    glAttachShader(r.name,v); glAttachShader(r.name,f); glLinkProgram(r.name); glDeleteShader(v); glDeleteShader(f);
    GLint ok = 0; glGetProgramiv(r.name,GL_LINK_STATUS,&ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(r.name,sizeof(log),NULL,log); fgo_log(b->log,3,log); glDeleteProgram(r.name); return FGO_DRIVER_ERROR; }
    b->resources[b->count++] = r; *out = b->count; return check(b,"create shader program");
}
static fgo_status draw(void *p, fgo_resource v, fgo_resource i, fgo_resource t, fgo_resource s, uint32_t count) {
    gl_backend *b = p; gl_resource *vr=resource(b,v,1), *ir=resource(b,i,1), *tr=resource(b,t,2), *sr=resource(b,s,3);
    if (!vr || !ir || !tr || !sr || vr->usage != FGO_BUFFER_VERTEX || ir->usage != FGO_BUFFER_INDEX_U16 || (uint64_t)count*2 > ir->bytes || ir->max_index >= vr->bytes/sizeof(fgo_vertex) || count > INT32_MAX || b->drawn) return FGO_INVALID;
    glBindFramebuffer(GL_FRAMEBUFFER,b->framebuffer); glViewport(0,0,b->width,b->height);
    glDisable(GL_DITHER); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
    glBindVertexArray(b->vao); glBindBuffer(GL_ARRAY_BUFFER,vr->name); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,ir->name);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,sizeof(fgo_vertex),(const void *)0);
    glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,sizeof(fgo_vertex),(const void *)(2*sizeof(float)));
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glUseProgram(sr->name); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,tr->name);
    glUniform1i(glGetUniformLocation(sr->name,"image"),0); glDrawElements(GL_TRIANGLES,count,GL_UNSIGNED_SHORT,NULL);
    b->drawn = 1; b->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    return check(b,"indexed draw and fence");
}
static fgo_status synchronize(void *p) {
    gl_backend *b=p; if(!b->drawn || !b->fence) return FGO_INVALID;
    GLenum result = glClientWaitSync(b->fence,GL_SYNC_FLUSH_COMMANDS_BIT,UINT64_C(10000000000));
    if (result != GL_ALREADY_SIGNALED && result != GL_CONDITION_SATISFIED) {
        fgo_log(b->log,3,"GL fence timed out or failed after 10 seconds"); return FGO_DRIVER_ERROR;
    }
    glDeleteSync(b->fence); b->fence=NULL; b->synchronized=1; return check(b,"wait fence");
}
static fgo_status present(void *p, uint8_t *rgba, uint64_t bytes) {
    gl_backend *b=p; (void)bytes; if(!b->synchronized) return FGO_INVALID;
    glBindFramebuffer(GL_FRAMEBUFFER,b->framebuffer); glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,b->width,b->height,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
    size_t row=(size_t)b->width*4;
    for(uint32_t y=0;y<b->height/2;y++) for(size_t x=0;x<row;x++) {
        uint8_t temp=rgba[y*row+x]; rgba[y*row+x]=rgba[(b->height-1-y)*row+x]; rgba[(b->height-1-y)*row+x]=temp;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER,b->framebuffer); glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    glBlitFramebuffer(0,0,b->width,b->height,0,0,b->width,b->height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    if (!SwapBuffers(b->window.dc)) return FGO_DRIVER_ERROR;
    fgo_window_pump(); return check(b,"capture and present");
}
static void destroy(void *p) {
    gl_backend *b=p;
    if(b->context) {
        wglMakeCurrent(b->window.dc,b->context);
        if(b->drawn) glFinish();
        if(b->fence && glDeleteSync) glDeleteSync(b->fence);
        for(uint32_t i=0;i<b->count;i++) {
            gl_resource *r=&b->resources[i];
            if(r->kind==1) glDeleteBuffers(1,&r->name);
            if(r->kind==2) glDeleteTextures(1,&r->name);
            if(r->kind==3) glDeleteProgram(r->name);
        }
        if(b->framebuffer && glDeleteFramebuffers) glDeleteFramebuffers(1,&b->framebuffer);
        if(b->color) glDeleteTextures(1,&b->color);
        if(b->vao && glDeleteVertexArrays) glDeleteVertexArrays(1,&b->vao);
        wglMakeCurrent(NULL,NULL); wglDeleteContext(b->context);
    }
    fgo_window_destroy(&b->window); if(b->module) FreeLibrary(b->module); free(b);
}
fgo_status fgo_gl_create(uint32_t width,uint32_t height,fgo_diagnostics log,void **out,fgo_backend_ops *ops) {
    gl_backend *b=calloc(1,sizeof(*b)); if(!b) return FGO_UNAVAILABLE;
    b->width=width; b->height=height; b->log=log;
    if(!fgo_window_create(&b->window,width,height,"Owned renderer-001 OpenGL")) {destroy(b);return FGO_UNAVAILABLE;}
    PIXELFORMATDESCRIPTOR pfd={0}; pfd.nSize=sizeof(pfd);pfd.nVersion=1;
    pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;pfd.cAlphaBits=8;
    int format=ChoosePixelFormat(b->window.dc,&pfd);
    if(!format || !SetPixelFormat(b->window.dc,format,&pfd)) {destroy(b);return FGO_DRIVER_ERROR;}
    b->module=LoadLibraryExW(L"opengl32.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32); b->context=wglCreateContext(b->window.dc);
    if(!b->module || !b->context || !wglMakeCurrent(b->window.dc,b->context)) {destroy(b);return FGO_DRIVER_ERROR;}
    typedef HGLRC (WINAPI *create_context_fn)(HDC,HGLRC,const int *);
    create_context_fn create=(create_context_fn)resolve(b,"wglCreateContextAttribsARB");
    const int attributes[]={0x2091,3,0x2092,3,0x9126,1,0};
    HGLRC modern=create ? create(b->window.dc,NULL,attributes) : NULL;
    if(!modern) {fgo_log(log,3,"GL3.3 core context unavailable");destroy(b);return FGO_UNAVAILABLE;}
    wglMakeCurrent(NULL,NULL);wglDeleteContext(b->context);b->context=modern;
    if(!wglMakeCurrent(b->window.dc,b->context)) {destroy(b);return FGO_DRIVER_ERROR;}
    char message[1024]; snprintf(message,sizeof(message),"GL vendor=%s renderer=%s version=%s",glGetString(GL_VENDOR),glGetString(GL_RENDERER),glGetString(GL_VERSION));fgo_log(log,0,message);
#define LOAD(name) name=(name##_fn)resolve(b,#name); if(!name) {fgo_log(log,3,"Missing " #name);destroy(b);return FGO_UNAVAILABLE;}
    LOAD(glGenBuffers) LOAD(glBindBuffer) LOAD(glBufferData) LOAD(glDeleteBuffers)
    LOAD(glGenVertexArrays) LOAD(glBindVertexArray) LOAD(glDeleteVertexArrays) LOAD(glVertexAttribPointer) LOAD(glEnableVertexAttribArray)
    LOAD(glCreateShader) LOAD(glShaderSource) LOAD(glCompileShader) LOAD(glGetShaderiv) LOAD(glGetShaderInfoLog) LOAD(glDeleteShader)
    LOAD(glCreateProgram) LOAD(glAttachShader) LOAD(glLinkProgram) LOAD(glGetProgramiv) LOAD(glGetProgramInfoLog) LOAD(glDeleteProgram) LOAD(glUseProgram)
    LOAD(glGetUniformLocation) LOAD(glUniform1i) LOAD(glActiveTexture)
    LOAD(glGenFramebuffers) LOAD(glBindFramebuffer) LOAD(glFramebufferTexture2D) LOAD(glCheckFramebufferStatus) LOAD(glDeleteFramebuffers) LOAD(glBlitFramebuffer)
    LOAD(glFenceSync) LOAD(glClientWaitSync) LOAD(glDeleteSync)
    glGenVertexArrays(1,&b->vao); glBindVertexArray(b->vao);
    glGenTextures(1,&b->color);glBindTexture(GL_TEXTURE_2D,b->color);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glGenFramebuffers(1,&b->framebuffer);glBindFramebuffer(GL_FRAMEBUFFER,b->framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,b->color,0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE || check(b,"initialize RGBA8 target")) {destroy(b);return FGO_DRIVER_ERROR;}
    *ops=(fgo_backend_ops){buffer,texture,shader,draw,synchronize,present,destroy}; *out=b;return FGO_OK;
}
