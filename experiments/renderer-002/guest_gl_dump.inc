/* OpenGL executor diagnostics (included by guest_gl.c): FGO_GL_DUMP_FRAME=<present>[,<present>...] writes the
 * attachments of every framebuffer the image drew into during that frame, each time it leaves the framebuffer, to
 * <run>/gldump_<n>/ with an index of per-channel value ranges. The same files as the Vulkan executor's FGO_VK_DUMP_FRAME,
 * so the two backends can be compared pass by pass. Read-only: only reads attachments back (private run output). */
#include <math.h>
typedef void (APIENTRY *gd_fb_param_fn)(GLuint,GLenum,GLenum,GLint *);
typedef void (APIENTRY *gd_tex_level_fn)(GLuint,GLint,GLenum,GLint *);
typedef void (APIENTRY *gd_tex_sub_fn)(GLuint,GLint,GLint,GLint,GLint,GLsizei,GLsizei,GLsizei,GLenum,GLenum,GLsizei,void *);
typedef void (APIENTRY *gd_bind_fb_fn)(GLenum,GLuint);
static gd_fb_param_fn gd_fb_param;static gd_tex_level_fn gd_tex_level;static gd_tex_sub_fn gd_tex_sub;static gd_bind_fb_fn gd_bind_fb;
static char gd_capture_dir[1024];
static uint64_t gd_frames[16];static unsigned gd_frame_count,gd_next;static uint64_t gd_frame;
static uint32_t gd_fb,gd_draws,gd_pass,gd_items;static FILE *gd_index;static char gd_dir[1200];static float *gd_px;static size_t gd_px_size;
static void gd_init(void){
    const char *e=getenv("FGO_GL_DUMP_FRAME");
    for(const char *q=e;q&&*q&&gd_frame_count<16;){char *end;unsigned long long v=strtoull(q,&end,10);if(end==q)break;if(v)gd_frames[gd_frame_count++]=v;q=*end==','?end+1:end;}
    if(gd_frame_count)gd_frame=gd_frames[gd_next++];
    gd_fb_param=(gd_fb_param_fn)wglGetProcAddress("glGetNamedFramebufferAttachmentParameteriv");gd_tex_level=(gd_tex_level_fn)wglGetProcAddress("glGetTextureLevelParameteriv");
    gd_tex_sub=(gd_tex_sub_fn)wglGetProcAddress("glGetTextureSubImage");gd_bind_fb=(gd_bind_fb_fn)wglGetProcAddress("glBindFramebuffer");
}
static void gd_write(const char *name,const float *px,uint32_t w,uint32_t h,int depth,uint32_t pass,uint32_t slot,uint32_t tex,uint32_t fmt){
    float mn[4]={INFINITY,INFINITY,INFINITY,INFINITY},mx[4]={-INFINITY,-INFINITY,-INFINITY,-INFINITY};unsigned long long nans=0,infs=0;
    for(size_t i=0;i<(size_t)w*h*4;++i){float v=px[i];if(v!=v){nans++;continue;}if(isinf(v)){infs++;continue;}int c=(int)(i&3);if(v<mn[c])mn[c]=v;if(v>mx[c])mx[c]=v;}
    char path[1400];snprintf(path,sizeof path,"%s/%s",gd_dir,name);FILE *f=fopen(path,"wb");
    if(f){uint32_t row=(w*3+3)&~3u,size=54+row*h;uint8_t hd[54]={'B','M'};memcpy(hd+2,&size,4);hd[10]=54;hd[14]=40;memcpy(hd+18,&w,4);memcpy(hd+22,&h,4);hd[26]=1;hd[28]=24;
        fwrite(hd,1,54,f);uint8_t *line=calloc(1,row);float lo=depth?mn[0]:0.0f,hi=depth?mx[0]:1.0f;if(hi<=lo)hi=lo+1e-6f;
        for(uint32_t y=0;y<h;++y){for(uint32_t x=0;x<w;++x){const float *o=px+((size_t)y*w+x)*4;for(int c=0;c<3;++c){float v=(o[2-c]-lo)/(hi-lo);if(v!=v)v=1.0f;if(v<0)v=0;if(v>1)v=1;line[3*x+c]=(uint8_t)(v*255.0f+0.5f);}}fwrite(line,1,row,f);}
        free(line);fclose(f);}
    if(gd_index)fprintf(gd_index,"%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%g\t%g\t%g\t%g\t%g\t%g\t%g\t%g\t%llu\t%llu\t\n",name,pass,slot,tex,fmt,w,h,gd_draws,mn[0],mx[0],mn[1],mx[1],mn[2],mx[2],mn[3],mx[3],nans,infs);
}
static float *gd_buffer(size_t n){if(n>gd_px_size){free(gd_px);gd_px=malloc(n*sizeof(float));gd_px_size=gd_px?n:0;}return gd_px;}
/* the framebuffer the image is leaving: its attachments, if it drew into it */
static void gd_flush_pass(void){
    if(!gd_index||!gd_draws){gd_draws=0;return;}
    const uint32_t pass=gd_pass++;
    if(gd_fb==0){GLint vp[4];glGetIntegerv(GL_VIEWPORT,vp);GLint fw=1920,fh=1080;(void)vp;
        float *px=gd_buffer((size_t)fw*fh*4);if(px){GLint prev_read=0,prev_pack=4;glGetIntegerv(0x8CAA,&prev_read);glGetIntegerv(GL_PACK_ALIGNMENT,&prev_pack);
            gd_bind_fb(0x8CA8,0);glReadBuffer(GL_BACK);glPixelStorei(GL_PACK_ALIGNMENT,4);glReadPixels(0,0,fw,fh,GL_RGBA,GL_FLOAT,px);
            gd_bind_fb(0x8CA8,(GLuint)prev_read);glPixelStorei(GL_PACK_ALIGNMENT,prev_pack); /* the guest's state is restored */
            char n[64];snprintf(n,sizeof n,"%03u_0_t0.bmp",pass);gd_write(n,px,(uint32_t)fw,(uint32_t)fh,0,pass,0,0,0);}
        gd_draws=0;return;}
    static const GLenum atts[]={0x8CE0,0x8CE1,0x8CE2,0x8CE3,0x8CE4,0x8CE5,0x8CE6,0x8CE7,0x8D00};
    for(unsigned k=0;k<9;++k){GLint type=0,obj=0,level=0,layer=0,layered=0;
        gd_fb_param(gd_fb,atts[k],0x8CD0,&type);if(type!=0x1702)continue; /* GL_TEXTURE */
        gd_fb_param(gd_fb,atts[k],0x8CD1,&obj);gd_fb_param(gd_fb,atts[k],0x8CD2,&level);gd_fb_param(gd_fb,atts[k],0x8CD4,&layer);gd_fb_param(gd_fb,atts[k],0x8DA7,&layered);
        GLint w=0,h=0,fmt=0;gd_tex_level((GLuint)obj,level,0x1000,&w);gd_tex_level((GLuint)obj,level,0x1001,&h);gd_tex_level((GLuint)obj,level,0x1003,&fmt);
        if(w<=0||h<=0)continue;float *px=gd_buffer((size_t)w*h*4);if(!px)continue;
        const int depth=k==8;
        if(depth){float *d=px+(size_t)w*h*3;gd_tex_sub((GLuint)obj,level,0,0,layered?0:layer,w,h,1,0x1902,GL_FLOAT,(GLsizei)((size_t)w*h*4),d);
            for(size_t i=0;i<(size_t)w*h;++i){float v=d[i];px[i*4]=px[i*4+1]=px[i*4+2]=v;px[i*4+3]=1;}}
        else gd_tex_sub((GLuint)obj,level,0,0,layered?0:layer,w,h,1,GL_RGBA,GL_FLOAT,(GLsizei)((size_t)w*h*16),px);
        char n[64];snprintf(n,sizeof n,"%03u_%u_t%d%s.bmp",pass,depth?9:k,obj,depth?"_depth":"");gd_write(n,px,(uint32_t)w,(uint32_t)h,depth,pass,k,(uint32_t)obj,(uint32_t)fmt);}
    gd_draws=0;
}
static int gd_active(uint64_t present){return gd_frame&&present+1==gd_frame;}
static fgo_device *gd_device;static void gd_track(const char *name,const fgo_stream_args *a);static void gd_log_draw(void);
static void gd_on_call(const char *name,const fgo_stream_args *a,int draw,uint64_t present){
    gd_track(name,a);
    if(!gd_active(present))return;
    if(!gd_index){snprintf(gd_dir,sizeof gd_dir,"%s/gldump_%llu",gd_capture_dir,(unsigned long long)gd_frame);CreateDirectoryA(gd_dir,NULL);
        char p[1300];snprintf(p,sizeof p,"%s/index.tsv",gd_dir);gd_index=fopen(p,"wb");
        if(gd_index)fprintf(gd_index,"file\tpass\tslot\ttexture\tformat\tw\th\tdraws\tmin_r\tmax_r\tmin_g\tmax_g\tmin_b\tmax_b\tmin_a\tmax_a\tnan\tinf\tprograms\n");gd_pass=0;gd_draws=0;}
    if(draw){gd_draws++;gd_log_draw();return;}
    if(name[2]=='B'&&!strcmp(name,"glBindFramebuffer")){uint32_t target=(uint32_t)a->i[0],fb=(uint32_t)a->i[1];
        if((target==0x8D40||target==0x8CA9)&&fb!=gd_fb){gd_flush_pass();gd_fb=fb;}} /* textures are read by name: no binding changes */
}
static void gd_on_present(uint64_t present){
    if(!gd_active(present)||!gd_index)return;
    gd_flush_pass();fclose(gd_index);gd_index=NULL;
    gd_frame=gd_next<gd_frame_count?gd_frames[gd_next++]:0;
}
/* ---- per-draw state of the dump frame (units, samplers, uniform ranges, program by its shader sources) ---- */
typedef void (APIENTRY *gd_attached_fn)(GLuint,GLsizei,GLsizei *,GLuint *);
typedef void (APIENTRY *gd_shader_iv_fn)(GLuint,GLenum,GLint *);
typedef void (APIENTRY *gd_shader_src_fn)(GLuint,GLsizei,GLsizei *,char *);
static uint32_t gd_unit_tex[64][8],gd_unit_sampler[64],gd_program;static uint64_t gd_ubo[16][3];static int gd_ubo_unified;static uint64_t gd_ubo_addr[16][2];
static uint32_t gd_slot(uint32_t target){switch(target){case 0x0DE0:return 0;case 0x0DE1:return 1;case 0x806F:return 2;case 0x8513:return 3;case 0x8C1A:return 4;case 0x9009:return 5;case 0x8C2A:return 6;default:return 7;}}
static void gd_track(const char *name,const fgo_stream_args *a){
    if(gd_index&&!strcmp(name,"glBufferAddressRangeNV")&&(uint32_t)a->i[0]==0x8F20&&a->i[3]>=40){fgo_buffer_view v;uint32_t w[10]={0};memset(&v,0,sizeof v);
        if(fgo_address_resolve(gd_device,a->i[2],40,&v)==FGO_OK&&fgo_buffer_read(gd_device,v.resource,v.offset,w,40)==FGO_OK){
            fprintf(gd_index,"# bytes %llx:",(unsigned long long)a->i[2]);for(int k=0;k<10;++k)fprintf(gd_index," %08x",w[k]);fprintf(gd_index,"\n");}}
    if(!strcmp(name,"glBindMultiTextureEXT")){uint32_t u=(uint32_t)a->i[0]-0x84C0;if(u<64)gd_unit_tex[u][gd_slot((uint32_t)a->i[1])]=(uint32_t)a->i[2];}
    else if(!strcmp(name,"glBindTextures")){uint32_t f=(uint32_t)a->i[0];int n=(int)a->i[1];const uint32_t *t=(const uint32_t*)(uintptr_t)a->i[2];
        for(int k=0;k<n&&f+k<64;++k){if(!t||!t[k]){memset(gd_unit_tex[f+k],0,sizeof gd_unit_tex[0]);continue;}GLint tg=0;gd_tex_level(t[k],0,0x1003,&tg);(void)tg;
            /* the texture's own target is not queryable without binding; slot 1 (2D) unless already known */gd_unit_tex[f+k][1]=t[k];}}
    else if(!strcmp(name,"glBindSampler")){uint32_t u=(uint32_t)a->i[0];if(u<64)gd_unit_sampler[u]=(uint32_t)a->i[1];}
    else if(!strcmp(name,"glBindSamplers")){uint32_t f=(uint32_t)a->i[0];int n=(int)a->i[1];const uint32_t *s=(const uint32_t*)(uintptr_t)a->i[2];for(int k=0;k<n&&f+k<64;++k)gd_unit_sampler[f+k]=s?s[k]:0;}
    else if(!strcmp(name,"glUseProgram"))gd_program=(uint32_t)a->i[0];
    else if(!strcmp(name,"glBindBufferRange")&&(uint32_t)a->i[0]==0x8A11&&a->i[1]<16){gd_ubo[a->i[1]][0]=a->i[2];gd_ubo[a->i[1]][1]=a->i[3];gd_ubo[a->i[1]][2]=a->i[4];}
    else if(!strcmp(name,"glBindBufferBase")&&(uint32_t)a->i[0]==0x8A11&&a->i[1]<16){gd_ubo[a->i[1]][0]=a->i[2];gd_ubo[a->i[1]][1]=0;gd_ubo[a->i[1]][2]=0;}
    else if(!strcmp(name,"glEnableClientState")&&(uint32_t)a->i[0]==0x936E)gd_ubo_unified=1;
    else if(!strcmp(name,"glDisableClientState")&&(uint32_t)a->i[0]==0x936E)gd_ubo_unified=0;
    else if(!strcmp(name,"glBufferAddressRangeNV")&&(uint32_t)a->i[0]==0x936F&&a->i[1]<16){gd_ubo_addr[a->i[1]][0]=a->i[2];gd_ubo_addr[a->i[1]][1]=a->i[3];}
}
static void gd_log_draw(void){
    if(!gd_index)return;
    static gd_attached_fn att;static gd_shader_iv_fn siv;static gd_shader_src_fn src;
    if(!att){att=(gd_attached_fn)wglGetProcAddress("glGetAttachedShaders");siv=(gd_shader_iv_fn)wglGetProcAddress("glGetShaderiv");src=(gd_shader_src_fn)wglGetProcAddress("glGetShaderSource");}
    fprintf(gd_index,"# draw program %u (",gd_program);
    GLuint sh[8];GLsizei n=0;if(att&&gd_program)att(gd_program,8,&n,sh);
    for(GLsizei k=0;k<n;++k){GLint type=0,len=0;siv(sh[k],0x8B4F,&type);siv(sh[k],0x8B88,&len);char *b=len>0?malloc((size_t)len):NULL;GLsizei got=0;if(b){src(sh[k],len,&got,b);}
        uint64_t h=0xcbf29ce484222325ULL;for(GLsizei q=0;q<got;++q){h^=(unsigned char)b[q];h*=0x100000001b3ULL;}free(b);fprintf(gd_index,"%s%04x_%016llx",k?" ":"",type,(unsigned long long)h);}
    fprintf(gd_index,"):");
    for(int u=0;u<16;++u){if(gd_ubo_unified&&gd_ubo_addr[u][0])fprintf(gd_index," ubo%d:addr/%llu",u,(unsigned long long)gd_ubo_addr[u][1]);
        else if(gd_ubo[u][0])fprintf(gd_index," ubo%d:b%llu+%llu/%llu",u,(unsigned long long)gd_ubo[u][0],(unsigned long long)gd_ubo[u][1],(unsigned long long)gd_ubo[u][2]);}
    for(int u=0;u<48;++u)for(int s=0;s<8;++s){uint32_t t=gd_unit_tex[u][s];if(!t)continue;GLint w=0,h=0,f=0;gd_tex_level(t,0,0x1000,&w);gd_tex_level(t,0,0x1001,&h);gd_tex_level(t,0,0x1003,&f);
        fprintf(gd_index," u%d:t%u(slot%d %dx%d fmt%x s%u)",u,t,s,w,h,f,gd_unit_sampler[u]);}
    fprintf(gd_index,"\n");
}
