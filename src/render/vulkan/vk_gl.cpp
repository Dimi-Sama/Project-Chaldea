/* Vulkan renderer, guest executor: what its versions share. See vk_gl.h. */
#include "vk_gl.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

namespace fgovk {

/* what ends the open pass before a submission (vk_submit) */
static void end_rendering_cb(GLExec *e){if(e->rendering&&e->bound_cmd==e->d->sub.open_cmd)end_pass(e,"submit");else{e->rendering=false;e->end_reason=nullptr;e->end_detail=0;}}

void gl_note(GLExec *e,const char *reason,const char *fmt,...){char b[900];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);gl_noted(e,reason,b);}
/* ---------------------------------------------------------------- open / close */
GLExec *gl_open(Device *d,fgo_device *dev,const char *capture_dir){
    GLExec *e=new GLExec();e->d=d;e->dev=dev;e->log=d->log;
    /* GL's initial vertex array state: attribute i reads vertex buffer binding i (VERTEX_ATTRIB_BINDING = i) */
    for(uint32_t i=0;i<16;++i)e->s.attrib[i].binding=i;
    if(capture_dir)e->capture_dir=capture_dir;
    e->directory=e->capture_dir.c_str();
    if(capture_dir)d->shutdown_dump_path=std::string(capture_dir)+"/vulkan-shutdown.dmp";
    vk_set_end_rendering(d,end_rendering_cb);
    glsl_init();
    /* Guest pointer atomics address buffers; shared-memory support does not make buffer float adds available. */
    glsl_emulate_float_atomics=!d->float_atomic_add;
    state_open(e);
    if(!frame_open(e)){vk_set_end_rendering(d,nullptr);frame_forget(e);state_close(e);delete e;return nullptr;}
    return e;
}
void gl_close(GLExec *e){frame_close(e);vk_set_end_rendering(e->d,nullptr);frame_forget(e);state_close(e);delete e;}
void gl_stats(GLExec *e,fgo_stream_stats *o){*o=e->stats;}
}
