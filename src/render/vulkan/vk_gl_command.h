/* What the handlers of the guest's commands (vk_gl_frame.cpp, vk_gl_state.cpp) are written with.
 * Arguments arrive in the guest's calling order: integer-class values in a->i[n] (32-bit parameters in their low half),
 * float parameters 0..3 in a->x[n], later float parameters in the low half of a->i[n] (Windows x64 convention). */
#ifndef FGO_VK_GL_COMMAND_H
#define FGO_VK_GL_COMMAND_H
#include "vk_gl.h"
namespace fgovk {
#define U(n) ((uint32_t)a->i[n])
#define I(n) ((int32_t)a->i[n])
#define P(n) ((void*)(uintptr_t)a->i[n])
inline float F(const fgo_stream_args *a,int n){uint32_t v=n<4?(uint32_t)a->x[n]:(uint32_t)a->i[n];float f;memcpy(&f,&v,4);return f;}
inline double Dd(const fgo_stream_args *a,int n){uint64_t v=n<4?a->x[n]:a->i[n];double f;memcpy(&f,&v,8);return f;}
#define H(name) static fgo_status h_##name(GLExec *e,const fgo_stream_args *a,uint64_t *r)
#define UNUSED (void)e;(void)a;(void)r
inline uint32_t target_slot(uint32_t target){
    switch(target){case GL_TEXTURE_1D:return 0;case GL_TEXTURE_2D:return 1;case GL_TEXTURE_3D:return 2;case GL_TEXTURE_CUBE_MAP:return 3;case GL_TEXTURE_2D_ARRAY:return 4;
        case GL_TEXTURE_CUBE_MAP_ARRAY:return 5;case GL_TEXTURE_BUFFER:return 6;case GL_TEXTURE_1D_ARRAY:case GL_TEXTURE_RECTANGLE:return 7;default:return 1;}
}
inline uint32_t new_name(GLExec *e){return e->next_name++;}
}
#endif
