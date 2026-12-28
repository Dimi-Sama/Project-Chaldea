/* Owned uniform-layout probe. No guest code or assets.
 *
 * The image declares some uniform blocks without a layout qualifier ("shared" in GL: the implementation's choice) and
 * keeps 64-bit texture handles, GPU pointers and scalar arrays in them. The Vulkan translation must lay them out the way
 * the device's OpenGL compiler did. This probe compiles owned blocks of the same member shapes, with and without std140,
 * and prints the driver's own offsets and array strides (glGetActiveUniformsiv). Prints one JSON object. */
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
static const char *fragment=
    "#version 450\n#extension GL_NV_gpu_shader5 : enable\n#extension GL_NV_shader_buffer_load : enable\n"
    "struct Rec { vec4 a; vec4 b; };\n"
    "layout(binding = 0) uniform SharedB { vec4 s_v; uint64_t s_h[4]; float s_f[3]; Rec* s_p; vec3 s_v3; float s_x; uint64_t s_one; ivec4 s_iv; };\n"
    "layout(std140, binding = 1) uniform Std140B { vec4 t_v; uint64_t t_h[4]; float t_f[3]; Rec* t_p; vec3 t_v3; float t_x; uint64_t t_one; ivec4 t_iv; };\n"
    "layout(location = 0) out vec4 result;\n"
    "void main(){ result = s_v + t_v + vec4(float(s_h[1]+t_h[2]+s_one+t_one), s_f[2]+t_f[1], s_x+t_x+s_v3.x+t_v3.y, float(s_iv.x+t_iv.y)) + s_p[0].a + t_p[0].b; }\n";
typedef void (APIENTRY *indices_fn)(GLuint,GLsizei,const char *const *,GLuint *);
typedef void (APIENTRY *active_fn)(GLuint,GLsizei,const GLuint *,GLenum,GLint *);
int main(void) {
    const char *failure=NULL;int result=1;HWND window=NULL;HDC dc=NULL;HGLRC bootstrap=NULL,context=NULL;
    WNDCLASSA cls={0};cls.style=CS_OWNDC;cls.lpfnWndProc=DefWindowProcA;
    cls.hInstance=GetModuleHandleA(NULL);cls.lpszClassName="FGOOwnedLayoutProbe";
    if(!RegisterClassA(&cls)){failure="RegisterClassA";goto done;}
    window=CreateWindowA(cls.lpszClassName,"Owned layout probe",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,64,64,NULL,NULL,cls.hInstance,NULL);
    if(!window || !(dc=GetDC(window))){failure="CreateWindowA/GetDC";goto done;}
    PIXELFORMATDESCRIPTOR pfd={0};pfd.nSize=sizeof pfd;pfd.nVersion=1;pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;
    int format=ChoosePixelFormat(dc,&pfd);if(!format || !SetPixelFormat(dc,format,&pfd)){failure="SetPixelFormat";goto done;}
    bootstrap=wglCreateContext(dc);if(!bootstrap || !wglMakeCurrent(dc,bootstrap)){failure="bootstrap context";goto done;}
    module=GetModuleHandleA("opengl32.dll");
    create_context_fn create=(create_context_fn)resolve("wglCreateContextAttribsARB");
    const int attributes[]={0x9126,2,0};context=create?create(dc,NULL,attributes):NULL;
    if(!context || !wglMakeCurrent(dc,context)){failure="compatibility context";goto done;}
    create_shader_fn create_shader=(create_shader_fn)resolve("glCreateShader");source_fn shader_source=(source_fn)resolve("glShaderSource");
    object_fn compile_shader=(object_fn)resolve("glCompileShader"),link_program=(object_fn)resolve("glLinkProgram");
    get_fn shader_get=(get_fn)resolve("glGetShaderiv"),program_get=(get_fn)resolve("glGetProgramiv");
    create_program_fn create_program=(create_program_fn)resolve("glCreateProgram");attach_fn attach=(attach_fn)resolve("glAttachShader");
    indices_fn indices=(indices_fn)resolve("glGetUniformIndices");active_fn active=(active_fn)resolve("glGetActiveUniformsiv");
    if(!create_shader||!shader_source||!compile_shader||!link_program||!shader_get||!program_get||!create_program||!attach||!indices||!active){failure="entry points";goto done;}
    GLint ok=0,linked=0;GLuint v=create_shader(0x8b31),f=create_shader(0x8b30),p=create_program();
    shader_source(v,1,&vertex,NULL);compile_shader(v);shader_source(f,1,&fragment,NULL);compile_shader(f);shader_get(f,0x8b81,&ok);
    attach(p,v);attach(p,f);link_program(p);program_get(p,0x8b82,&linked);
    printf("{\"renderer\":\"");for(const char *s=(const char *)glGetString(GL_RENDERER);s&&*s;s++)if(*s!='"'&&*s!='\\'&&(unsigned char)*s>=32)putchar(*s);
    printf("\",\"compiled\":%d,\"linked\":%d,\"members\":{",ok,linked);
    static const char *names[]={"s_v","s_h[0]","s_f[0]","s_p","s_v3","s_x","s_one","s_iv","t_v","t_h[0]","t_f[0]","t_p","t_v3","t_x","t_one","t_iv"};
    GLuint idx[16];indices(p,16,names,idx);
    for(int i=0;i<16;i++){GLint off=-1,stride=-1;if(idx[i]!=0xFFFFFFFFu){active(p,1,&idx[i],0x8A3B,&off);active(p,1,&idx[i],0x8A3C,&stride);}
        printf("%s\"%s\":{\"offset\":%d,\"arrayStride\":%d}",i?",":"",names[i],off,stride);}
    printf("}}\n");result=0;
done:
    if(failure)printf("{\"failure\":\"%s\"}\n",failure);
    wglMakeCurrent(NULL,NULL);if(context)wglDeleteContext(context);if(bootstrap)wglDeleteContext(bootstrap);
    if(window){if(dc)ReleaseDC(window,dc);DestroyWindow(window);}
    return result;
}
