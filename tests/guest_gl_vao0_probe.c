/* Owned context/state probe. No guest code or assets. Reproduces the context
 * chain in renderer-002/opengl.c and guest_gl.c, without the renderer workload. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef HGLRC (WINAPI *create_context_fn)(HDC,HGLRC,const int *);
typedef void (APIENTRY *attrib_query_fn)(GLuint,GLenum,GLint *);
typedef void (APIENTRY *dsa_format_fn)(GLuint,GLuint,GLint,GLenum,GLboolean,GLuint);
typedef void (APIENTRY *bound_format_fn)(GLuint,GLint,GLenum,GLboolean,GLuint);
typedef void (APIENTRY *create_vao_fn)(GLsizei,GLuint *);
typedef void (APIENTRY *bind_vao_fn)(GLuint);
typedef void (APIENTRY *delete_vao_fn)(GLsizei,const GLuint *);
static HMODULE module;
static unsigned state_checks,state_violations;
static PROC resolve(const char *name) {
    PROC p=wglGetProcAddress(name);
    if((uintptr_t)p<=3 || (intptr_t)p==-1)p=GetProcAddress(module,name);
    return p;
}
static void json_string(const char *s) {
    putchar('"');for(;s && *s;s++) {
        unsigned char c=(unsigned char)*s;
        if(c=='"' || c=='\\')putchar('\\');
        if(c<32)printf("\\u%04x",c);else putchar(c);
    }putchar('"');
}
static void drain(void){while(glGetError()!=GL_NO_ERROR){}}
static void verify_format(attrib_query_fn query,GLuint index,GLint size,GLenum type,GLuint offset) {
    const GLenum fields[]={0x8623,0x8625,0x886a,0x82d5};
    const GLint expected[]={size,(GLint)type,0,(GLint)offset};
    for(unsigned k=0;k<4;k++) {
        GLint value=-1;query(index,fields[k],&value);GLenum error=glGetError();
        ++state_checks;if(error || value!=expected[k])++state_violations;
    }
}
static void attributes(attrib_query_fn query) {
    static const GLenum names[]={0x8622,0x8623,0x8624,0x8625,0x886a,0x88fd,0x874e,0x82d4,0x82d5};
    static const char *labels[]={"enabled","size","stride","type","normalized","integer","long","binding","relative_offset"};
    putchar('[');
    for(GLuint i=0;i<3;i++) {
        printf("%s{\"index\":%u",i?",":"",i);
        for(unsigned j=0;j<sizeof names/sizeof *names;j++) {
            GLint value=-1;query(i,names[j],&value);GLenum error=glGetError();
            printf(",\"%s\":%d,\"%s_error\":%u",labels[j],value,labels[j],error);
        }putchar('}');
    }putchar(']');
}
int main(void) {
    const char *failure=NULL;int result=1;HWND window=NULL;HDC dc=NULL;
    HGLRC bootstrap=NULL,core=NULL,compat=NULL;GLuint control=0;
    WNDCLASSA cls={0};cls.style=CS_OWNDC;cls.lpfnWndProc=DefWindowProcA;
    cls.hInstance=GetModuleHandleA(NULL);cls.lpszClassName="FGOOwnedVao0ProfileProbe";
    if(!RegisterClassA(&cls)){failure="RegisterClassA";goto done;}
    window=CreateWindowA(cls.lpszClassName,"Owned VAO0 profile probe",WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,CW_USEDEFAULT,640,480,NULL,NULL,cls.hInstance,NULL);
    if(!window || !(dc=GetDC(window))){failure="CreateWindowA/GetDC";goto done;}
    PIXELFORMATDESCRIPTOR pfd={0};pfd.nSize=sizeof pfd;pfd.nVersion=1;
    pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;
    pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;pfd.cAlphaBits=8;
    int format=ChoosePixelFormat(dc,&pfd);
    if(!format || !SetPixelFormat(dc,format,&pfd)){failure="pixel format";goto done;}
    module=LoadLibraryExW(L"opengl32.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    bootstrap=wglCreateContext(dc);
    if(!module || !bootstrap || !wglMakeCurrent(dc,bootstrap)){failure="bootstrap context";goto done;}
    create_context_fn create=(create_context_fn)resolve("wglCreateContextAttribsARB");
    const int core_attrs[]={0x2091,3,0x2092,3,0x9126,1,0};
    if(!create || !(core=create(dc,NULL,core_attrs))){failure="3.3 core context";goto done;}
    if(!wglMakeCurrent(NULL,NULL) || !wglDeleteContext(bootstrap)){failure="bootstrap release";goto done;}
    bootstrap=NULL;
    if(!wglMakeCurrent(dc,core)){failure="core current";goto done;}
    GLint core_major=0,core_minor=0,core_profile=0;
    char core_version[256]={0};
    const char *core_version_ptr=(const char *)glGetString(GL_VERSION);
    if(core_version_ptr)snprintf(core_version,sizeof core_version,"%s",core_version_ptr);
    drain();glGetIntegerv(0x821b,&core_major);glGetIntegerv(0x821c,&core_minor);
    glGetIntegerv(0x9126,&core_profile);GLenum core_query_error=glGetError();
    const int compat_attrs[]={0x9126,2,0};
    compat=create(dc,core,compat_attrs);
    if(!compat || !wglMakeCurrent(dc,compat)){failure="shared compatibility context";goto done;}
    attrib_query_fn query=(attrib_query_fn)resolve("glGetVertexAttribiv");
    dsa_format_fn dsa=(dsa_format_fn)resolve("glVertexArrayAttribFormat");
    bound_format_fn bound=(bound_format_fn)resolve("glVertexAttribFormat");
    create_vao_fn create_vao=(create_vao_fn)resolve("glCreateVertexArrays");
    bind_vao_fn bind=(bind_vao_fn)resolve("glBindVertexArray");
    delete_vao_fn del=(delete_vao_fn)resolve("glDeleteVertexArrays");
    if(!query || !dsa || !bound || !create_vao || !bind || !del){failure="required GL functions";goto done;}
    drain();GLint major=0,minor=0,profile=0,flags=0,vao=-1;
    glGetIntegerv(0x821b,&major);glGetIntegerv(0x821c,&minor);
    glGetIntegerv(0x9126,&profile);glGetIntegerv(0x821e,&flags);glGetIntegerv(0x85b5,&vao);
    GLenum context_error=glGetError();
    GLfloat legacy_color[4]={0};drain();glGetFloatv(GL_CURRENT_COLOR,legacy_color);
    GLenum legacy_query_error=glGetError();
    printf("{\"schema\":1,\"owned_only\":true,\"context_chain\":\"bootstrap -> 3.3 core -> shared highest compatibility\",\"window_hidden\":true,\"vendor\":");
    json_string((const char *)glGetString(GL_VENDOR));printf(",\"renderer\":");json_string((const char *)glGetString(GL_RENDERER));
    printf(",\"version\":");json_string((const char *)glGetString(GL_VERSION));
    printf(",\"device_context\":{\"requested_major\":3,\"requested_minor\":3,\"requested_profile_mask\":1,\"version\":");json_string(core_version);
    printf(",\"major\":%d,\"minor\":%d,\"profile_mask\":%d,\"query_error\":%u}",core_major,core_minor,core_profile,core_query_error);
    printf(",\"guest_context_attributes\":{\"requested_profile_mask\":2,\"version_attributes_present\":false},\"legacy_current_color_query\":{\"error\":%u,\"value\":[%.9g,%.9g,%.9g,%.9g]}",legacy_query_error,legacy_color[0],legacy_color[1],legacy_color[2],legacy_color[3]);
    printf(",\"major\":%d,\"minor\":%d,\"profile_mask\":%d,\"context_flags\":%d,\"initial_vao\":%d,\"context_query_error\":%u,\"initial_attributes\":",major,minor,profile,flags,vao,context_error);
    attributes(query);
    const GLint sizes[]={3,4,2};const GLenum types[]={GL_FLOAT,GL_UNSIGNED_BYTE,GL_FLOAT};const GLuint offsets[]={0,12,16};
    printf(",\"vao0_dsa_calls\":[");
    for(GLuint i=0;i<3;i++) {
        drain();dsa(0,i,sizes[i],types[i],GL_FALSE,offsets[i]);GLenum error=glGetError();
        printf("%s{\"vao\":0,\"index\":%u,\"size\":%d,\"type\":%u,\"normalized\":0,\"relative_offset\":%u,\"error\":%u,\"attributes_after\":",i?",":"",i,sizes[i],types[i],offsets[i],error);
        attributes(query);putchar('}');
        ++state_checks;if(error)++state_violations;
        verify_format(query,i,sizes[i],types[i],offsets[i]);
    }printf("]");
    /* Positive control: same format calls on an actual created VAO. */
    drain();create_vao(1,&control);GLenum creation_error=glGetError();
    printf(",\"nonzero_control\":{\"vao\":%u,\"creation_error\":%u,\"call_errors\":[",control,creation_error);
    for(GLuint i=0;i<3;i++){drain();dsa(control,i,sizes[i],types[i],GL_FALSE,offsets[i]);printf("%s%u",i?",":"",glGetError());}
    bind(control);printf("],\"bind_error\":%u,\"attributes\":",glGetError());attributes(query);printf("}");
    for(GLuint i=0;i<3;i++)verify_format(query,i,sizes[i],types[i],offsets[i]);
    bind(0);drain();bound(0,3,GL_FLOAT,GL_FALSE,0);GLenum bound_error=glGetError();
    printf(",\"bound_default_control\":{\"index\":0,\"error\":%u,\"attributes\":",bound_error);attributes(query);printf("}");
    del(1,&control);control=0;GLenum deletion_error=glGetError();
    int cleanup=1;glFinish();if(!wglMakeCurrent(dc,core))cleanup=0;
    if(!wglDeleteContext(compat))cleanup=0;else compat=NULL;
    if(!wglMakeCurrent(NULL,NULL))cleanup=0;
    if(!wglDeleteContext(core))cleanup=0;else core=NULL;
    if(!ReleaseDC(window,dc))cleanup=0;else dc=NULL;
    if(!DestroyWindow(window))cleanup=0;else window=NULL;
    if(!FreeLibrary(module))cleanup=0;else module=NULL;
    if(!UnregisterClassA(cls.lpszClassName,cls.hInstance))cleanup=0;
    printf(",\"state_checks\":%u,\"state_violations\":%u,\"control_delete_error\":%u,\"cleanup_ok\":%s}\n",state_checks,state_violations,deletion_error,cleanup?"true":"false");
    result=cleanup && !state_violations && !context_error && !creation_error && !deletion_error && control==0?0:1;
done:
    if(failure){fprintf(stderr,"owned probe failed: %s (Win32 %lu)\n",failure,GetLastError());wglMakeCurrent(NULL,NULL);}
    if(compat)wglDeleteContext(compat);if(core)wglDeleteContext(core);if(bootstrap)wglDeleteContext(bootstrap);
    if(dc)ReleaseDC(window,dc);if(window)DestroyWindow(window);if(module)FreeLibrary(module);
    return result;
}
