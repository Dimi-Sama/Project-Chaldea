#include "runtime.h"
#include "guest_extensions.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <ctype.h>
enum { SERVICE_LIMIT=8, NAME_LIMIT=64 };
typedef struct { fgo_service api; char name[NAME_LIMIT]; } service_record;
struct fgo_runtime {
    char roots[4][FGO_HOST_PATH_CAPACITY];
    fgo_runtime_config config;
    fgo_diagnostics diagnostics;
    fgo_capture_fn capture; void *capture_user;
    fgo_input *input; fgo_deck *deck; fgo_channel *messages; fgo_device *graphics;
    service_record services[SERVICE_LIMIT];
    uint32_t service_count,started_count,ready_count,state,core_active,lifecycle_busy,callback_active;
    uint64_t startup_started_ns,startup_timeout_ns;
    fgo_status failure;
    const fgo_guest_r4_extensions *guest_r4;
};
static fgo_status config_valid(const fgo_runtime_config *c) {
    return !c || c->version!=1 || c->width<16 || c->width>4096 || c->height<16 || c->height>4096 ||
        c->backend>3 || c->target_fps<30 || c->target_fps>240 ? FGO_INVALID : FGO_OK;
}
void fgo_runtime_config_default(fgo_runtime_config *c) {
    if (c) *c=(fgo_runtime_config){1,128,128,1,60};
}
fgo_status fgo_runtime_config_parse(const char *text, uint32_t bytes, fgo_runtime_config *out) {
    if (!text || !out || bytes>4096 || memchr(text,0,bytes)) return FGO_INVALID;
    fgo_runtime_config c; fgo_runtime_config_default(&c); uint32_t seen=0,pos=0;
    while (pos<bytes) {
        char line[128]; uint32_t n=0;
        while (pos<bytes && text[pos]!='\n') { if (n+1>=sizeof(line)) return FGO_INVALID; line[n++]=text[pos++]; }
        if (pos<bytes) pos++; if (n && line[n-1]=='\r') n--; line[n]=0;
        char *start=line; while (*start==' ' || *start=='\t') start++;
        char *end=start+strlen(start); while (end>start && (end[-1]==' ' || end[-1]=='\t')) *--end=0;
        if (!*start || *start=='#') continue;
        char *equals=strchr(start,'='); if (!equals) return FGO_INVALID; *equals++=0;
        uint32_t bit=0,*value=NULL;
        if (!strcmp(start,"runtime.version")) { bit=1; value=&c.version; }
        else if (!strcmp(start,"renderer.width")) { bit=2; value=&c.width; }
        else if (!strcmp(start,"renderer.height")) { bit=4; value=&c.height; }
        else if (!strcmp(start,"renderer.backend")) { bit=8; value=&c.backend; }
        else if (!strcmp(start,"timing.target_fps")) { bit=16; value=&c.target_fps; }
        else return FGO_INVALID;
        if (seen&bit || !*equals) return FGO_INVALID; seen|=bit;
        uint64_t number=0;
        for (const char *p=equals; *p; p++) { if (*p<'0' || *p>'9') return FGO_INVALID; number=number*10+(uint32_t)(*p-'0'); if (number>UINT32_MAX) return FGO_INVALID; }
        *value=(uint32_t)number;
    }
    fgo_status s=config_valid(&c); if (!s) *out=c; return s;
}
static uint32_t same_character(char a,char b) {
#ifdef _WIN32
    return tolower((unsigned char)a)==tolower((unsigned char)b);
#else
    return a==b;
#endif
}
static uint32_t under(const char *path,const char *root) {
    size_t n=strlen(root),i=0; for (;i<n;i++) if (!path[i] || !same_character(path[i],root[i])) return 0;
    return !path[i] || path[i]=='/' || root[n-1]=='/';
}
static fgo_status join(const char *root,const char *relative,char out[FGO_HOST_PATH_CAPACITY]) {
    if (!relative || !*relative || relative[0]=='/') return FGO_INVALID;
    const char *p=relative;
    while (*p) {
        const char *start=p; while (*p && *p!='/') {
            unsigned char c=(unsigned char)*p;
            if (c<32 || c==127 || strchr("\\:*?\"<>|",c)) return FGO_INVALID;
            p++;
        }
        size_t n=(size_t)(p-start);
        if (!n || start[n-1]=='.' || start[n-1]==' ' || (n==1 && start[0]=='.') || (n==2 && start[0]=='.' && start[1]=='.')) return FGO_INVALID;
        char stem[5]={0}; size_t j=0; while (j<n && j<4 && start[j]!='.') { stem[j]=(char)toupper((unsigned char)start[j]); j++; }
        if (!strcmp(stem,"CON") || !strcmp(stem,"NUL") || !strcmp(stem,"PRN") || !strcmp(stem,"AUX") ||
            ((j==4 && (!memcmp(stem,"COM",3) || !memcmp(stem,"LPT",3))) && stem[3]>='1' && stem[3]<='9' && (n==4 || start[4]=='.'))) return FGO_INVALID;
        if (*p) { p++; if (!*p) return FGO_INVALID; }
    }
    int n=snprintf(out,FGO_HOST_PATH_CAPACITY,"%s%s%s",root,root[strlen(root)-1]=='/' ? "" : "/",relative);
    return n<0 || n>=FGO_HOST_PATH_CAPACITY ? FGO_INVALID : FGO_OK;
}
fgo_status fgo_runtime_config_load(const char *data_root,const char *relative,fgo_runtime_config *out) {
    if (!out) return FGO_INVALID;
    char root[FGO_HOST_PATH_CAPACITY],path[FGO_HOST_PATH_CAPACITY],text[4096]; uint64_t bytes=0;
    fgo_status s=fgo_host_root(data_root,root); if (!s) s=join(root,relative,path);
    if (!s) s=fgo_host_read(path,text,sizeof(text),&bytes);
    return s ? s : fgo_runtime_config_parse(text,(uint32_t)bytes,out);
}
fgo_status fgo_runtime_read(fgo_runtime *r,uint32_t root,const char *relative,void *out,uint64_t capacity,uint64_t *bytes) {
    if (!r || root>3) return FGO_INVALID; char path[FGO_HOST_PATH_CAPACITY];
    fgo_status s=join(r->roots[root],relative,path); return s ? s : fgo_host_read(path,out,capacity,bytes);
}
fgo_status fgo_runtime_save_read(fgo_runtime *r,const char *relative,void *out,uint64_t capacity,uint64_t *bytes) {
    if(!r) return FGO_INVALID; char path[FGO_HOST_PATH_CAPACITY];
    fgo_status s=join(r->roots[FGO_ROOT_STATE],relative,path); return s?s:fgo_host_save_read(path,out,capacity,bytes);
}
fgo_status fgo_runtime_save_replace(fgo_runtime *r,const char *relative,const void *data,uint64_t bytes) {
    if(!r) return FGO_INVALID; char path[FGO_HOST_PATH_CAPACITY];
    fgo_status s=join(r->roots[FGO_ROOT_STATE],relative,path); return s?s:fgo_host_save_replace(path,data,bytes);
}
fgo_status fgo_runtime_write(fgo_runtime *r,uint32_t root,const char *relative,const void *data,uint64_t bytes) {
    if (!r || root==FGO_ROOT_DATA || root>3) return FGO_INVALID; char path[FGO_HOST_PATH_CAPACITY];
    fgo_status s=join(r->roots[root],relative,path); return s ? s : fgo_host_write(path,data,bytes,0);
}
fgo_status fgo_runtime_log(fgo_runtime *r,uint32_t severity,const char *subsystem,const char *message) {
    if (!r || !subsystem || !*subsystem || strlen(subsystem)>=64 || !message || strlen(message)>=768) return FGO_INVALID;
    char clean[768]; size_t n=strlen(message);
    for (size_t i=0;i<n;i++) clean[i]=(message[i]=='\r' || message[i]=='\n' || (unsigned char)message[i]<32) ? ' ' : message[i]; clean[n]=0;
    for (const char *p=subsystem;*p;p++) if (!isalnum((unsigned char)*p) && *p!='-' && *p!='_') return FGO_INVALID;
    char line[1024],path[FGO_HOST_PATH_CAPACITY];
    int count=snprintf(line,sizeof(line),"[%" PRIu64 "][%u][%s] %s\n",fgo_host_monotonic_ns(),severity,subsystem,clean);
    if (count<0 || count>=(int)sizeof(line)) return FGO_INVALID;
    fgo_status s=join(r->roots[FGO_ROOT_LOG],"runtime.log",path); if (!s) s=fgo_host_write(path,line,(uint64_t)count,1);
    if (!s) { uint32_t previous=r->callback_active; r->callback_active=1; fgo_log(r->diagnostics,severity,clean); r->callback_active=previous; } return s;
}
uint64_t fgo_runtime_monotonic_ns(void) { return fgo_host_monotonic_ns(); }
fgo_status fgo_runtime_create(const fgo_runtime_desc *desc,fgo_runtime **out) {
    if (!desc || !out || config_valid(&desc->config) || !desc->startup_timeout_ns) return FGO_INVALID;
    fgo_runtime *r=calloc(1,sizeof(*r)); if (!r) return FGO_UNAVAILABLE;
    char writable[FGO_HOST_PATH_CAPACITY]; fgo_status s=fgo_host_root(desc->data_root_utf8,r->roots[0]);
    if (!s) s=fgo_host_root(desc->writable_root_utf8,writable);
    if (!s && (under(writable,r->roots[0]) || under(r->roots[0],writable))) s=FGO_INVALID;
    if (!s) s=fgo_host_directory(r->roots[0],0);
    const char *names[]={"state","cache","log"};
    for (uint32_t i=0;i<3 && !s;i++) { s=join(writable,names[i],r->roots[i+1]); if (!s) s=fgo_host_directory(r->roots[i+1],1); }
    r->config=desc->config; r->diagnostics=desc->diagnostics; r->capture=desc->capture; r->capture_user=desc->capture_user;
    r->startup_timeout_ns=desc->startup_timeout_ns;
    if (!s) s=fgo_input_create(&r->input); if (!s) s=fgo_deck_create(&r->deck); if (!s) s=fgo_channel_create(&r->messages);
    if (!s) s=fgo_runtime_log(r,0,"runtime","created explicit data/state/cache/log roots");
    if (s) { fgo_input_destroy(r->input); fgo_deck_destroy(r->deck); fgo_channel_destroy(r->messages); free(r); return s; }
    *out=r; return FGO_OK;
}
fgo_status fgo_runtime_add_service(fgo_runtime *r,const fgo_service *service) {
    if (!r || r->lifecycle_busy || r->callback_active || r->core_active || r->state!=FGO_RUNTIME_CREATED || !service || !service->name || !*service->name || strlen(service->name)>=NAME_LIMIT ||
        !service->start || !service->ready || !service->stop || r->service_count==SERVICE_LIMIT) return FGO_INVALID;
    for (uint32_t i=0;i<r->service_count;i++) if (!strcmp(r->services[i].name,service->name)) return FGO_INVALID;
    service_record *record=&r->services[r->service_count++]; record->api=*service; strcpy(record->name,service->name); record->api.name=record->name;
    return FGO_OK;
}
static fgo_status cleanup(fgo_runtime *r) {
    fgo_status s=FGO_OK;
    /* each step is logged before it runs: a fault during teardown then names its step */
    if (r->graphics) { (void)fgo_runtime_log(r,0,"lifecycle","stop: draining the graphics device"); s=fgo_device_drain(r->graphics);
        (void)fgo_runtime_log(r,0,"lifecycle","stop: releasing the graphics device"); fgo_device_destroy(r->graphics); r->graphics=NULL; }
    while (r->started_count) { service_record *service=&r->services[--r->started_count];
        char m[96]; snprintf(m,sizeof m,"stop: service %u",r->started_count); (void)fgo_runtime_log(r,0,"lifecycle",m); service->api.stop(service->api.user); }
    r->ready_count=0; return s;
}
static fgo_status fail(fgo_runtime *r,fgo_status status) {
    (void)cleanup(r); r->failure=status; r->state=FGO_RUNTIME_FAILED;
    (void)fgo_runtime_log(r,2,"lifecycle","startup failed; stopped successfully started services in reverse order"); return status;
}
static fgo_status start_next(fgo_runtime *r) {
    if (r->started_count<r->service_count) {
        service_record *s=&r->services[r->started_count]; fgo_status status=s->api.start(s->api.user);
        if (status) return fail(r,status); r->started_count++;
    }
    return FGO_UNAVAILABLE;
}
static fgo_status make_running(fgo_runtime *r) {
    if (r->config.backend) {
        fgo_device_desc desc={r->config.width,r->config.height,4*1024*1024,8*1024*1024,r->capture,r->capture_user,r->diagnostics};
        fgo_status s=fgo_device_create(r->config.backend,&desc,&r->graphics);
        /* Renderer fallback: when the Vulkan renderer cannot open (no Vulkan 1.3 device with the required features, no
           loader), the session renders with OpenGL and says so; the configuration then names the backend in use.
           FGO_RENDERER_FALLBACK=0 keeps the failure (validation runs). */
#ifdef _WIN32
        if (s && s!=FGO_INVALID && r->config.backend==3) {
            const char *fb=getenv("FGO_RENDERER_FALLBACK");
            if (!(fb && !strcmp(fb,"0"))) {
                char m[160]; snprintf(m,sizeof m,"Vulkan renderer unavailable (status %d, details above); rendering with OpenGL",(int)s);
                (void)fgo_runtime_log(r,2,"graphics",m);
                r->config.backend=1; s=fgo_device_create(r->config.backend,&desc,&r->graphics);
            }
        }
#endif
        if (s) return fail(r,s);
    }
    r->state=FGO_RUNTIME_RUNNING; fgo_status s=fgo_runtime_log(r,0,"lifecycle","services ready; runtime running"); if (s) return fail(r,s); return FGO_OK;
}
fgo_status fgo_runtime_start(fgo_runtime *r) {
    if (!r || r->lifecycle_busy || r->callback_active || r->core_active || r->state!=FGO_RUNTIME_CREATED) return FGO_INVALID;
    r->lifecycle_busy=1; r->startup_started_ns=fgo_host_monotonic_ns();
    if (!r->startup_started_ns) { fgo_status s=fail(r,FGO_UNAVAILABLE); r->lifecycle_busy=0; return s; }
    r->state=FGO_RUNTIME_STARTING;
    fgo_status s=r->service_count ? start_next(r) : make_running(r); r->lifecycle_busy=0; return s;
}
static fgo_status poll_internal(fgo_runtime *r) {
    if (r->state==FGO_RUNTIME_RUNNING) return FGO_OK;
    if (r->state==FGO_RUNTIME_FAILED) return r->failure;
    if (r->state!=FGO_RUNTIME_STARTING) return FGO_INVALID;
    uint64_t now=fgo_host_monotonic_ns();
    if (!now || now<r->startup_started_ns || now-r->startup_started_ns>=r->startup_timeout_ns) return fail(r,FGO_UNAVAILABLE);
    service_record *service=&r->services[r->ready_count]; fgo_status status=service->api.ready(service->api.user);
    if (status==FGO_UNAVAILABLE) return status; if (status) return fail(r,status); r->ready_count++;
    return r->ready_count==r->service_count ? make_running(r) : start_next(r);
}
fgo_status fgo_runtime_poll(fgo_runtime *r) {
    if (!r || r->lifecycle_busy || r->callback_active || r->core_active) return FGO_INVALID;
    r->lifecycle_busy=1; fgo_status s=poll_internal(r); r->lifecycle_busy=0; return s;
}
static fgo_status stop_internal(fgo_runtime *r) {
    if (r->state==FGO_RUNTIME_STOPPED) return FGO_OK;
    r->state=FGO_RUNTIME_STOPPING; fgo_status s=cleanup(r); r->state=FGO_RUNTIME_STOPPED;
    fgo_status log_status=fgo_runtime_log(r,s ? 2 : 0,"lifecycle","runtime stopped"); return s ? s : log_status;
}
fgo_status fgo_runtime_stop(fgo_runtime *r) {
    if (!r || r->lifecycle_busy || r->callback_active || r->core_active || r->state==FGO_RUNTIME_STOPPING) return FGO_INVALID;
    r->lifecycle_busy=1; fgo_status s=stop_internal(r); r->lifecycle_busy=0; return s;
}
fgo_status fgo_runtime_destroy(fgo_runtime *r) {
    if (!r || r->lifecycle_busy || r->callback_active || r->core_active || r->state==FGO_RUNTIME_STOPPING) return FGO_INVALID;
    if (r->guest_r4) return FGO_UNAVAILABLE; /* Profile callbacks still borrow this runtime. */
    r->lifecycle_busy=1; fgo_status s=stop_internal(r); fgo_input_destroy(r->input); fgo_deck_destroy(r->deck); fgo_channel_destroy(r->messages); free(r); return s;
}
uint32_t fgo_runtime_state(const fgo_runtime *r) { return r ? r->state : FGO_RUNTIME_FAILED; }
const fgo_runtime_config *fgo_runtime_configuration(const fgo_runtime *r) { return r ? &r->config : NULL; }
fgo_input *fgo_runtime_input(fgo_runtime *r) { return r ? r->input : NULL; }
fgo_deck *fgo_runtime_deck(fgo_runtime *r) { return r ? r->deck : NULL; }
fgo_channel *fgo_runtime_messages(fgo_runtime *r) { return r ? r->messages : NULL; }
fgo_device *fgo_runtime_graphics(fgo_runtime *r) { return r && r->state==FGO_RUNTIME_RUNNING ? r->graphics : NULL; }
const fgo_guest_r4_extensions *fgo_runtime_guest_r4_extensions(const fgo_runtime *r) {
    return r ? r->guest_r4 : NULL;
}
fgo_status fgo_runtime_register_guest_r4_extensions(fgo_runtime *r,const fgo_guest_r4_extensions *table) {
    if (!r || r->lifecycle_busy || r->callback_active) return FGO_INVALID;
    if (table) {
        if (table->interface_version!=FGO_GUEST_R4_EXTENSION_VERSION || !table->initialize || !table->thread_bytes ||
            !table->thread_initialize || !table->reset_outer_call || !table->statistics || !table->set_root_catch ||
            !table->escaped || !table->escaped_destroy || !table->callback) return FGO_INVALID;
        if (r->state!=FGO_RUNTIME_RUNNING || (r->guest_r4 && r->guest_r4!=table)) return FGO_UNAVAILABLE;
    }
    r->guest_r4=table; return FGO_OK;
}
const fgo_guest_r5_sax_extensions *fgo_runtime_guest_r5_sax_extensions(const fgo_runtime *r) { (void)r; return NULL; }
fgo_status fgo_runtime_execute(fgo_runtime *r,const fgo_core_api *core,uint32_t max_steps,uint32_t *completed) {
    if (!r || r->lifecycle_busy || r->callback_active || r->state!=FGO_RUNTIME_RUNNING || r->core_active || !core || core->interface_version!=1 ||
        !core->boot || !core->step || !core->shutdown || !max_steps || !completed) return FGO_INVALID;
    r->core_active=1; uint32_t count=0; fgo_status s=core->boot(core->user,r);
    while (!s && count<max_steps) { uint32_t next=0; s=core->step(core->user,r,&next); if (!s) count++; if (next>1) s=FGO_INVALID; if (!next) break; }
    core->shutdown(core->user,r); r->core_active=0; *completed=count; return s;
}
