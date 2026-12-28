/* guest_camera.h in C++: the reference of tests/camera_compare.cpp, and the program's own without cargo. */
#include "guest_camera.h"
#include "../camera_sample.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
enum { CAMERA_ROWS=8192,CAMERA_RECORD=0x1f8,CAMERA_BYTES=0xf4,CAMERA_PLANES=0xc0,CAMERA_TUPLES=64 };
struct CameraRow {
    uint64_t sequence=0,qpc=0,controls=0,renders=0,present_before=0,input_hash=0,view_hash=0,presented=0;
    uint32_t view=0,views=0,mode_observed=0,mode_main=0,mode_sub=0,frustum=0,scalar=0,flag=0,inputs_match=0,view_match=0,cache_bit=0,construction=0,extra=0,interpolated=0;
    float camera_jitter[2]={},record_jitter[2]={},working_jitter[2]={},eye[3]={},orig_eye[3]={},alpha=0;
};
struct CameraTuple{uint32_t site=0,vtable=0,target=0;uint64_t calls=0,first_control=0,last_control=0,first_render=0,last_render=0;};
struct fgo_camera {
    fgo_camera_host host;std::string directory,text;bool enabled=false,rebuild=false,finished=false,running=false,io_failed=false;
    uint64_t considered=0,rejected=0,invalid=0,rows=0,render_serial=0;std::vector<CameraRow> ring;
    struct{uint64_t displays=0,post_displays=0,considered=0,rejected=0,overflow=0;std::vector<CameraTuple> tuples;} callbacks;
    struct{struct Argument{uint64_t camera=0,render=0;uint32_t scalar=0,flag=0,construction=0;} pending[4];unsigned count=0;
        uint64_t considered=0,rejected=0,normal=0,configured=0,working=0,working_configured=0,overflow=0,matched=0,unmatched=0,working_invalid=0;} frustum;
    struct{uint64_t tested[2]={},last_control[2]={},stack_rejected=0,invalid_math=0,view=0,composed=0,derived=0,working_view=0,working_composed=0,canaries=0,all=0;} test;
};
typedef unsigned long long CameraU;
fgo_camera *fgo_camera_create(const fgo_camera_host *host){
    auto p=new fgo_camera;p->host=*host;p->directory=host->directory;p->enabled=host->flags&FGO_CAMERA_LOG;p->rebuild=p->enabled&&host->flags&FGO_CAMERA_REBUILD;return p;
}
void fgo_camera_destroy(fgo_camera *p){delete p;}
static bool camera_on(const fgo_camera *p){return p->enabled&&!p->finished&&!p->running;}
void fgo_camera_render(fgo_camera *p){if(camera_on(p)){++p->render_serial;p->frustum.count=0;}}
void fgo_camera_display(fgo_camera *p,uint32_t post){if(camera_on(p))++(post?p->callbacks.post_displays:p->callbacks.displays);}
void fgo_camera_frustum(fgo_camera *p,const fgo_camera_place *at,uint64_t camera,uint64_t derived,uint32_t scalar,uint32_t flag){
    if(!camera_on(p))return;
    auto &v=p->frustum;++v.considered;const auto &h=p->host;const uint64_t base=at->stack,end=base+h.stack_bytes,sp=at->sp,parent=at->make,configured=at->configure;
    uint64_t caller=0,parent_return=0,configured_return=0;const uint64_t working=h.image+0x198d6f0;
    if(end<base||sp<base||sp>end||end-sp<8||parent<base||parent>end||end-parent<8||!at->in_render||!fgo_camera_metadata::finite32(&scalar)||flag!=0||
       derived<base||derived>end||end-derived<CAMERA_PLANES||!h.read(sp,&caller,8)||caller!=h.image+0x68f85d||!h.read(parent,&parent_return,8)){++v.rejected;return;}
    if(camera==working&&parent_return==h.image+0x691ac0){++v.working;return;}
    if(camera==working&&parent_return==h.image+0x691b61){++v.working_configured;return;}
    uint32_t construction=0;
    if(parent_return==h.image+0x691a76){construction=1;++v.normal;}
    else if(parent_return==h.image+0x68f5b4&&configured>=base&&configured<=end&&end-configured>=8&&h.read(configured,&configured_return,8)&&configured_return==h.image+0x691afc){construction=2;++v.configured;}
    if(!construction||camera<base||camera>end||end-camera<0x1b4||derived!=camera+0xf4){++v.rejected;return;}
    if(v.count==4){++v.overflow;return;}
    v.pending[v.count++]={camera,p->render_serial,scalar,flag,construction};
}
/* The game's own look-at, composition and planes, on the unused stack below SP: the camera at +0x40, its planes at +0x180, the
   camera without jitter at +0x280. */
static bool camera_matrices(fgo_camera *p,void *user,uint64_t scratch,uint32_t scalar){
    const uint64_t c=scratch+0x40,derived=scratch+0x180,g=scratch+0x280,sp=scratch-0x100;const auto &h=p->host;
    const uint64_t look[2][4]={{c+0x34,c,c+0xc,c+0x18},{g+0x34,g,g+0xc,g+0x18}},compose[2][4]={{c+0xa4,c+0x64,c+0x34,0},{g+0xa4,g+0x64,g+0x34,0}},planes[4]={c,derived,0,0};
    const bool camera=h.call(user,0x279af0,sp,look[0],4,nullptr)&0xff;h.call(user,0x27d820,sp,compose[0],3,nullptr);
    h.call(user,0x68f0e0,sp,planes,4,&scalar);
    const bool working=h.call(user,0x279af0,sp,look[1],4,&scalar)&0xff;h.call(user,0x27d820,sp,compose[1],3,&scalar);
    return camera&&working;
}
static bool camera_has_room(const fgo_camera *p,const fgo_camera_place *at){const uint64_t end=at->stack+p->host.stack_bytes;return end>=at->stack&&at->sp>=at->stack&&at->sp<=end&&at->sp-at->stack>=0x10000;}
/* An experiment: the same matrices from the same camera. Nothing is put anywhere. */
static void camera_test(fgo_camera *p,void *user,const fgo_camera_place *at,const uint8_t *record,const uint8_t *working,uint32_t scalar,uint32_t construction,uint64_t control){
    auto &v=p->test;const unsigned path=construction-1;if(!p->rebuild)return;
    if(v.tested[path]>=32||(v.tested[path]&&control-v.last_control[path]<30))return;
    if(!camera_has_room(p,at)){++v.stack_rejected;return;}
    ++v.tested[path];v.last_control[path]=control;
    const uint64_t scratch=(at->sp-0x2000)&~UINT64_C(15);uint8_t *const s=(uint8_t*)scratch,*const c=s+0x40,*const derived=s+0x180,*const g=s+0x280;
    memset(s,0xa5,0x400);memcpy(c,record+4,CAMERA_BYTES);memcpy(g,working,CAMERA_BYTES);
    p->running=true;bool finite=camera_matrices(p,user,scratch,scalar);p->running=false;
    for(unsigned i=0;i<CAMERA_BYTES;i+=4)finite=finite&&fgo_camera_metadata::finite32(c+i)&&fgo_camera_metadata::finite32(g+i);
    for(unsigned i=0;i<CAMERA_PLANES;i+=4)finite=finite&&fgo_camera_metadata::finite32(derived+i);
    bool canaries=true;
    for(uint8_t *b=s;b<s+0x400;++b)if(!(b>=c&&b<c+CAMERA_BYTES)&&!(b>=g&&b<g+CAMERA_BYTES)&&!(b>=derived&&b<derived+CAMERA_PLANES)&&*b!=0xa5)canaries=false;
    const bool planes=!memcmp(derived,record+0xf8,CAMERA_PLANES);
    v.invalid_math+=!finite;v.view+=!memcmp(c+0x34,record+4+0x34,0x30);v.composed+=!memcmp(c+0xa4,record+4+0xa4,0x40);v.derived+=planes;
    v.working_view+=!memcmp(g+0x34,working+0x34,0x30);v.working_composed+=!memcmp(g+0xa4,working+0xa4,0x40);v.canaries+=canaries;
    v.all+=finite&&canaries&&!memcmp(c,record+4,CAMERA_BYTES)&&!memcmp(g,working,CAMERA_BYTES)&&planes;
}
static void camera_between(fgo_camera *p,void *user,const fgo_camera_place *at,const uint8_t *record,const uint8_t *working,uint32_t scalar,uint64_t to){
    float camera[9],between[9];memcpy(camera,record+4,sizeof camera);
    if(!fgo_cadence_camera(p->host.cadence,camera,between)||!camera_has_room(p,at))return;
    const uint64_t scratch=(at->sp-0x2000)&~UINT64_C(15);uint8_t *const s=(uint8_t*)scratch;
    memcpy(s+0x40,record+4,CAMERA_BYTES);memcpy(s+0x280,working,CAMERA_BYTES);memcpy(s+0x40,between,sizeof between);memcpy(s+0x280,between,sizeof between);
    if(!camera_matrices(p,user,scratch,scalar))return;
    memcpy((void*)(to+4),s+0x40,CAMERA_BYTES);memcpy((void*)(to+0xf8),s+0x180,CAMERA_PLANES);memcpy((void*)(p->host.image+0x198d6f0),s+0x280,CAMERA_BYTES);
    ++p->host.cadence->camera_interpolations;
}
void fgo_camera_install(fgo_camera *p,void *user,const fgo_camera_place *at,uint64_t array,uint32_t count,const fgo_camera_moment *m){
    using namespace fgo_camera_metadata;if(!camera_on(p))return;
    ++p->considered;
    const auto &h=p->host;const uint64_t sp=at->sp,base=at->stack,end=base+h.stack_bytes;uint64_t caller=0;
    if(end<base||sp<base||sp>end||end-sp<0x68||!at->in_render||!h.read(sp,&caller,8)||caller!=h.image+0x27a674||array!=sp+0x68||count<1||count>4||array>end||
       count*CAMERA_RECORD>end-array){++p->rejected;return;}
    const auto read=[&](const void *from,void *to,uint32_t bytes){return !h.read((uint64_t)from,to,bytes);};
    uint8_t records[4*CAMERA_RECORD],working[CAMERA_BYTES];
    if(!copy_records((void*)array,records,count*CAMERA_RECORD,read)){++p->invalid;return;}
    const uint64_t now=h.now();uint64_t working_inputs=0,working_view=0;
    const bool working_valid=copy_records((void*)(h.image+0x198d6f0),working,sizeof working,read)&&floats_hash(working,13,&working_inputs)&&floats_hash(working+0x34,12,&working_view)&&
        finite32(working+0xec)&&finite32(working+0xf0);
    if(!working_valid)++p->frustum.working_invalid;
    for(uint32_t index=0;index<count;++index){const uint8_t *record=records+index*CAMERA_RECORD,*camera=record+4;CameraRow row;const uint64_t place=array+index*CAMERA_RECORD;
        if(!floats_hash(camera,13,&row.input_hash)||!floats_hash(camera+0x34,12,&row.view_hash)||!finite32(camera+0xec)||!finite32(camera+0xf0)||
           !finite32(record+0x1d0)||!finite32(record+0x1d4)){++p->invalid;continue;}
        memcpy(row.camera_jitter,camera+0xec,8);memcpy(row.record_jitter,record+0x1d0,8);
        for(unsigned i=0;i<p->frustum.count;++i){const auto &a=p->frustum.pending[i];
            if(a.render==p->render_serial&&a.camera==place+4){row.frustum=1;row.scalar=a.scalar;row.flag=a.flag;row.construction=a.construction;break;}}
        ++(row.frustum?p->frustum.matched:p->frustum.unmatched);
        if(working_valid){row.inputs_match=working_inputs==row.input_hash;row.view_match=working_view==row.view_hash;memcpy(row.working_jitter,working+0xec,8);}
        uint8_t bit=0;h.read(h.image+0x1cb27f4,&bit,1);row.cache_bit=bit&1;
        const bool one=working_valid&&count==1&&row.frustum;const fgo_cadence &pace=*h.cadence;
        if(one&&row.inputs_match&&row.view_match)camera_test(p,user,at,record,working,row.scalar,row.construction,m->controls);
        const uint64_t before=pace.camera_interpolations;memcpy(row.orig_eye,camera,12);
        if(one)camera_between(p,user,at,record,working,row.scalar,place);
        row.extra=pace.enabled&&pace.is_extra_render;row.alpha=row.extra?(float)pace.current_alpha:0.f;row.interpolated=pace.camera_interpolations!=before;
        uint8_t used[0x64];
        if(copy_records((void*)(place+4),used,sizeof used,read)){memcpy(row.eye,used,12);if(!floats_hash(used+0x34,12,&row.presented))row.presented=0;}
        row.sequence=++p->rows;row.qpc=now;row.controls=m->counted?m->controls:pace.controls_run;row.renders=m->counted?m->renders:p->render_serial;row.present_before=m->presents;
        row.view=index;row.views=count;row.mode_observed=m->mode_observed;row.mode_main=m->mode_main;row.mode_sub=m->mode_sub;
        if(p->ring.size()<CAMERA_ROWS)p->ring.push_back(row);else p->ring[(row.sequence-1)%CAMERA_ROWS]=row;
    }
}
void fgo_camera_callback(fgo_camera *p,uint64_t sp,uint64_t base,uint64_t vtable,uint64_t target,uint32_t site,const fgo_camera_moment *m){
    if(!p->enabled||p->finished)return;
    auto &v=p->callbacks;const auto &h=p->host;++v.considered;
    const uint32_t slot=site==0x3c635d?0x40:0x38,ret=site==0x3c635d?0x3c6360:0x3c6550;const uint64_t end=base+h.stack_bytes,table=vtable-h.image,to=target-h.image;uint64_t caller=0;
    if(end<base||sp<base||sp>end||end-sp<8||table>=h.image_bytes||to>=h.image_bytes||h.image_bytes-table<slot+8||!h.read(sp,&caller,8)||caller!=h.image+ret){++v.rejected;return;}
    CameraTuple *tuple=nullptr;for(auto &t:v.tuples)if(t.site==site&&t.vtable==table&&t.target==to){tuple=&t;break;}
    if(!tuple){
        if(v.tuples.size()==CAMERA_TUPLES){++v.overflow;return;}
        /* The image does not change: its table is looked at once, and the object behind it never. */
        uint64_t actual=0;if(!h.read_only(vtable+slot,8)||!h.read(vtable+slot,&actual,8)||actual!=target){++v.rejected;return;}
        v.tuples.push_back({});tuple=&v.tuples.back();tuple->site=site;tuple->vtable=(uint32_t)table;tuple->target=(uint32_t)to;tuple->first_control=m->controls;tuple->first_render=m->renders;
    }
    ++tuple->calls;tuple->last_control=m->controls;tuple->last_render=m->renders;
}
void fgo_camera_finish(fgo_camera *p){
    if(!p->enabled||p->finished)return;p->finished=true;
    if(p->rows){FILE *f=fopen((p->directory+"/timing-cameras.tsv").c_str(),"wb");
        if(!f)p->io_failed=true;
        else{
            fprintf(f,"sample\tt_ms\tcontrols\trenders\tpresent_before\tview\tviews\tcamera_input_hash\tview_hash\tcamera_jitter_x\tcamera_jitter_y\trecord_jitter_x\trecord_jitter_y\tmode_observed\tmode_main\tmode_sub\tfrustum_observed\tfrustum_scalar_bits\tfrustum_r9b\tworking_inputs_match\tworking_view_match\tworking_jitter_x\tworking_jitter_y\tcache_bit\tconstruction\textra_render\tinterpolated\tpresented_view_hash\teye_x\teye_y\teye_z\talpha\torig_eye_x\torig_eye_y\torig_eye_z\n");
            for(uint64_t i=p->rows>CAMERA_ROWS?p->rows-CAMERA_ROWS:0;i<p->rows;++i){const auto &r=p->ring[i%CAMERA_ROWS];
                fprintf(f,"%llu\t%.6f\t%llu\t%llu\t%llu\t%u\t%u\t%016llx\t%016llx\t%.9g\t%.9g\t%.9g\t%.9g\t%u\t%u\t%u\t%u\t%08x\t%u\t%u\t%u\t%.9g\t%.9g\t%u\t%u\t%u\t%u\t%016llx\t%.9g\t%.9g\t%.9g\t%.6f\t%.9g\t%.9g\t%.9g\n",
                    (CameraU)r.sequence,(double)(int64_t)(r.qpc-p->host.origin)*1000.0/(double)p->host.hz,(CameraU)r.controls,(CameraU)r.renders,(CameraU)r.present_before,r.view,r.views,
                    (CameraU)r.input_hash,(CameraU)r.view_hash,(double)r.camera_jitter[0],(double)r.camera_jitter[1],(double)r.record_jitter[0],(double)r.record_jitter[1],
                    r.mode_observed,r.mode_main,r.mode_sub,r.frustum,r.scalar,r.flag,r.inputs_match,r.view_match,(double)r.working_jitter[0],(double)r.working_jitter[1],r.cache_bit,r.construction,
                    r.extra,r.interpolated,(CameraU)r.presented,(double)r.eye[0],(double)r.eye[1],(double)r.eye[2],(double)r.alpha,(double)r.orig_eye[0],(double)r.orig_eye[1],(double)r.orig_eye[2]);}
            if(ferror(f))p->io_failed=true;if(fclose(f))p->io_failed=true;
        }}
    p->ring.clear();
}
static void camera_add(std::string &to,const char *format,...){char t[2048];va_list l;va_start(l,format);vsnprintf(t,sizeof t,format,l);va_end(l);to+=t;}
const char *fgo_camera_report(fgo_camera *p,uint32_t part){
    auto &out=p->text;out.clear();const auto yes=[](bool b){return b?"true":"false";};const auto &x=p->test;const bool tested=x.tested[0]+x.tested[1];
    if(part){
        camera_add(out,"{\"enabled\":%s,\"experiment\":\"alpha1 original look-at/composition/frustum calls in owned unused stack scratch; no installation\",\"guestScratchWrites\":%s,\"guestCameraWrites\":false,\"cadenceChanged\":false,\"boundPerConstruction\":32,",yes(p->rebuild),yes(tested));
        camera_add(out,"\"normalTests\":%llu,\"configuredTests\":%llu,\"stackRejected\":%llu,\"invalidMath\":%llu,\"viewEqual\":%llu,\"composedEqual\":%llu,\"derivedEqual\":%llu,\"workingViewEqual\":%llu,\"workingComposedEqual\":%llu,\"canariesEqual\":%llu,\"allBytesEqual\":%llu}",
            (CameraU)x.tested[0],(CameraU)x.tested[1],(CameraU)x.stack_rejected,(CameraU)x.invalid_math,(CameraU)x.view,(CameraU)x.composed,(CameraU)x.derived,(CameraU)x.working_view,(CameraU)x.working_composed,(CameraU)x.canaries,(CameraU)x.all);
        return out.c_str();
    }
    camera_add(out,"{\"schema\":\"fgoac.camera-timing/1\",\"enabled\":%s,\"guestStateWrites\":%s,\"guestCameraWrites\":false,\"cadenceChanged\":false,"
        "\"callerRva\":\"27a394\",\"sampleRva\":\"c04010\",\"source\":\"validated owner guest stack; 13 finite pose/lens inputs and 12 affine-view floats; signed zero canonicalized; jitter excluded from hashes\",",yes(p->enabled),yes(tested));
    camera_add(out,"\"log\":\"timing-cameras.tsv\",\"ringRows\":%u,\"callsConsidered\":%llu,\"callsRejected\":%llu,\"invalidSamples\":%llu,\"samples\":%llu,\"overwrittenRows\":%llu,"
        "\"jitterIndexKnown\":false,\"modelPoseKnown\":false,\"uniqueAnimationFramesPerSecond\":null,\"allocationFailed\":false,\"ioFailed\":%s",
        CAMERA_ROWS,(CameraU)p->considered,(CameraU)p->rejected,(CameraU)p->invalid,(CameraU)p->rows,(CameraU)(p->rows>CAMERA_ROWS?p->rows-CAMERA_ROWS:0),yes(p->io_failed));
    const auto &c=p->callbacks;
    camera_add(out,",\"callbacks\":{\"managerDisplayEntries\":%llu,\"managerPostDisplayEntries\":%llu,\"callsConsidered\":%llu,\"rejected\":%llu,\"overflow\":%llu,\"tupleBound\":%u,\"tuples\":[",
        (CameraU)c.displays,(CameraU)c.post_displays,(CameraU)c.considered,(CameraU)c.rejected,(CameraU)c.overflow,CAMERA_TUPLES);
    for(size_t i=0;i<c.tuples.size();++i){const auto &t=c.tuples[i];
        camera_add(out,"%s{\"siteRva\":\"%x\",\"slot\":%u,\"vtableRva\":\"%x\",\"targetRva\":\"%x\",\"calls\":%llu,\"firstControl\":%llu,\"lastControl\":%llu,\"firstRender\":%llu,\"lastRender\":%llu}",
            i?",":"",t.site,t.site==0x3c635d?0x40:0x38,t.vtable,t.target,(CameraU)t.calls,(CameraU)t.first_control,(CameraU)t.last_control,(CameraU)t.first_render,(CameraU)t.last_render);}
    const auto &a=p->frustum;
    camera_add(out,"]},\"frustumArguments\":{\"helperRva\":\"68f0e0\",\"returnRva\":\"68f85d\",\"scalarRegister\":\"XMM2.low32\",\"constructionLegend\":\"1=normal691a76;2=configured68f5b4 within691afc\",");
    camera_add(out,"\"callsConsidered\":%llu,\"rejected\":%llu,\"normalMainRecords\":%llu,\"configuredMainRecords\":%llu,\"zeroJitterWorkingRecords\":%llu,\"configuredZeroJitterWorkingRecords\":%llu,\"overflow\":%llu,\"matchedAtInstall\":%llu,\"unmatchedAtInstall\":%llu,\"invalidWorkingCameras\":%llu}}",
        (CameraU)a.considered,(CameraU)a.rejected,(CameraU)a.normal,(CameraU)a.configured,(CameraU)a.working,(CameraU)a.working_configured,(CameraU)a.overflow,(CameraU)a.matched,(CameraU)a.unmatched,(CameraU)a.working_invalid);
    return out.c_str();
}
