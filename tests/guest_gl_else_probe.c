/* Owned preprocessor probe. No guest code or assets.
 *
 * One captured guest stage carries a conditional with two #else branches
 * (#if 0 / #elif 1 / #else / #else / #endif), which the device's OpenGL
 * compiler accepts and the pinned SPIR-V compiler rejects. This probe asks the
 * actual OpenGL compiler which branches it keeps, with owned shader text of
 * the same directive shape: each branch declares its own uniform and the
 * active-uniform list is the answer. Prints one JSON object. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef HGLRC (WINAPI *create_context_fn)(HDC,HGLRC,const int *);
typedef GLuint (APIENTRY *create_shader_fn)(GLenum);
typedef void (APIENTRY *source_fn)(GLuint,GLsizei,const char *const *,const GLint *);
typedef void (APIENTRY *object_fn)(GLuint);
typedef void (APIENTRY *get_fn)(GLuint,GLenum,GLint *);
typedef GLuint (APIENTRY *create_program_fn)(void);
typedef void (APIENTRY *attach_fn)(GLuint,GLuint);
typedef GLint (APIENTRY *location_fn)(GLuint,const char *);
static HMODULE module;
static PROC resolve(const char *name) {
    PROC p=wglGetProcAddress(name);
    if((uintptr_t)p<=3 || (intptr_t)p==-1)p=GetProcAddress(module,name);
    return p;
}
static const char *vertex="#version 450\nvoid main(){gl_Position=vec4(0.0,0.0,0.0,1.0);}\n";
/* Shape under test: the taken branch is the #elif; two #else branches follow. */
static const char *shape_a=
    "#version 450\n"
    "uniform float u_if;\nuniform float u_elif;\nuniform float u_else1;\nuniform float u_else2;\n"
    "layout(location=0) out vec4 result;\n"
    "void main(){\n"
    " result=vec4(0.0);\n"
    "#if 0\n"
    " result+=vec4(u_if);\n"
    "#elif 1\n"
    " result+=vec4(u_elif);\n"
    "#else\n"
    " result+=vec4(u_else1);\n"
    "#else\n"
    " result+=vec4(u_else2);\n"
    "#endif\n"
    "}\n";
/* Control shape: no branch taken before the first #else. */
static const char *shape_b=
    "#version 450\n"
    "uniform float u_if;\nuniform float u_else1;\nuniform float u_else2;\n"
    "layout(location=0) out vec4 result;\n"
    "void main(){\n"
    " result=vec4(0.0);\n"
    "#if 0\n"
    " result+=vec4(u_if);\n"
    "#else\n"
    " result+=vec4(u_else1);\n"
    "#else\n"
    " result+=vec4(u_else2);\n"
    "#endif\n"
    "}\n";
static create_shader_fn create_shader;static source_fn shader_source;static object_fn compile_shader,link_program,delete_shader,delete_program;
static get_fn shader_get,program_get;static create_program_fn create_program;static attach_fn attach;static location_fn location;
static int shape(const char *label,const char *fragment,const char *const *names,unsigned count,int last) {
    GLint compiled=0,linked=0;GLuint v=create_shader(0x8b31),f=create_shader(0x8b30),p=create_program();
    shader_source(v,1,&vertex,NULL);compile_shader(v);shader_source(f,1,&fragment,NULL);compile_shader(f);shader_get(f,0x8b81,&compiled);
    attach(p,v);attach(p,f);link_program(p);program_get(p,0x8b82,&linked);
    printf("\"%s\":{\"compiled\":%d,\"linked\":%d,\"active\":{",label,compiled,linked);
    for(unsigned i=0;i<count;i++)printf("%s\"%s\":%s",i?",":"",names[i],compiled&&linked&&location(p,names[i])>=0?"true":"false");
    printf("}}%s",last?"":",");
    delete_program(p);delete_shader(v);delete_shader(f);
    return compiled&&linked;
}
int main(void) {
    const char *failure=NULL;int result=1;HWND window=NULL;HDC dc=NULL;HGLRC bootstrap=NULL,context=NULL;
    WNDCLASSA cls={0};cls.style=CS_OWNDC;cls.lpfnWndProc=DefWindowProcA;
    cls.hInstance=GetModuleHandleA(NULL);cls.lpszClassName="FGOOwnedElseProbe";
    if(!RegisterClassA(&cls)){failure="RegisterClassA";goto done;}
    window=CreateWindowA(cls.lpszClassName,"Owned preprocessor probe",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,64,64,NULL,NULL,cls.hInstance,NULL);
    if(!window || !(dc=GetDC(window))){failure="CreateWindowA/GetDC";goto done;}
    PIXELFORMATDESCRIPTOR pfd={0};pfd.nSize=sizeof pfd;pfd.nVersion=1;pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;
    pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;
    int format=ChoosePixelFormat(dc,&pfd);
    if(!format || !SetPixelFormat(dc,format,&pfd)){failure="SetPixelFormat";goto done;}
    bootstrap=wglCreateContext(dc);
    if(!bootstrap || !wglMakeCurrent(dc,bootstrap)){failure="bootstrap context";goto done;}
    module=GetModuleHandleA("opengl32.dll");
    create_context_fn create=(create_context_fn)resolve("wglCreateContextAttribsARB");
    const int attributes[]={0x2091,4,0x2092,5,0x9126,1,0};
    context=create?create(dc,NULL,attributes):NULL;
    if(!context || !wglMakeCurrent(dc,context)){failure="4.5 core context";goto done;}
    create_shader=(create_shader_fn)resolve("glCreateShader");shader_source=(source_fn)resolve("glShaderSource");
    compile_shader=(object_fn)resolve("glCompileShader");link_program=(object_fn)resolve("glLinkProgram");
    delete_shader=(object_fn)resolve("glDeleteShader");delete_program=(object_fn)resolve("glDeleteProgram");
    shader_get=(get_fn)resolve("glGetShaderiv");program_get=(get_fn)resolve("glGetProgramiv");
    create_program=(create_program_fn)resolve("glCreateProgram");attach=(attach_fn)resolve("glAttachShader");
    location=(location_fn)resolve("glGetUniformLocation");
    if(!create_shader||!shader_source||!compile_shader||!link_program||!delete_shader||!delete_program||!shader_get||!program_get||!create_program||!attach||!location){failure="shader entry points";goto done;}
    printf("{\"renderer\":\"");for(const char *s=(const char *)glGetString(GL_RENDERER);s&&*s;s++)if(*s!='"'&&*s!='\\'&&(unsigned char)*s>=32)putchar(*s);
    printf("\",\"version\":\"");for(const char *s=(const char *)glGetString(GL_VERSION);s&&*s;s++)if(*s!='"'&&*s!='\\'&&(unsigned char)*s>=32)putchar(*s);
    printf("\",");
    const char *a[]={"u_if","u_elif","u_else1","u_else2"},*b[]={"u_if","u_else1","u_else2"};
    shape("elif_taken_then_two_else",shape_a,a,4,0);shape("none_taken_then_two_else",shape_b,b,3,1);
    printf("}\n");result=0;
done:
    if(failure)printf("{\"failure\":\"%s\"}\n",failure);
    wglMakeCurrent(NULL,NULL);if(context)wglDeleteContext(context);if(bootstrap)wglDeleteContext(bootstrap);
    if(window){if(dc)ReleaseDC(window,dc);DestroyWindow(window);}
    return result;
}
