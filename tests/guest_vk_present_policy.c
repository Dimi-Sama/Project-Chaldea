/* Owned actual Vulkan swap-policy oracle. No game data, guest image, draw,
   presentation, swapchain reconfiguration or global display changes. */
#include "guest_vk_resources.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"Vulkan FIFO policy line%d: %s\n",__LINE__,#x); goto failed; } ++checks; } while (0)
static void diagnostic(void *user, uint32_t severity, const char *message) {
    (void)user;
    if (severity) fprintf(stderr,"Vulkan FIFO policy[%u]: %s\n",severity,message);
}
static int owned_output(const char *input, char *path, size_t bytes) {
    if (!_fullpath(path,input,bytes)) return 0;
    for (char *p=path; *p; ++p) if (*p=='/') *p='\\';
    int build=0;
    for (char *p=path; *p; ++p) if (*p=='\\') {
        if (!_strnicmp(p,"\\build\\",7)) build=1;
        if (!_strnicmp(p,"\\reference\\",11) || !_strnicmp(p,"\\games\\",7)) return 0;
        if (p-path>2) {
            char saved=*p; *p=0; DWORD attributes=GetFileAttributesA(path); *p=saved;
            if (attributes==INVALID_FILE_ATTRIBUTES || (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
        }
    }
    DWORD attributes=GetFileAttributesA(path);
    return build && attributes!=INVALID_FILE_ATTRIBUTES &&
        (attributes&FILE_ATTRIBUTE_DIRECTORY) && !(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
}
static int read_ledger(const char *directory, const char *name, char text[4096]) {
    char path[2304]; int n=snprintf(path,sizeof path,"%s/%s",directory,name);
    if (n<1 || (size_t)n>=sizeof path) return 0;
    FILE *file=fopen(path,"rb"); if (!file) return 0;
    size_t bytes=fread(text,1,4095,file); int good=!ferror(file) && feof(file);
    if (fclose(file)) good=0;
    text[bytes]=0; return good;
}
static int field(const char *text, const char *name, uint64_t *out) {
    char key[96]; int n=snprintf(key,sizeof key,"\"%s\":",name);
    if (n<1 || (size_t)n>=sizeof key) return 0;
    const char *p=strstr(text,key); if (!p) return 0; p+=n;
    if (*p<'0' || *p>'9') return 0;
    errno=0; char *end=NULL; unsigned long long value=strtoull(p,&end,10);
    if (errno || end==p || (*end!=',' && *end!='}')) return 0;
    *out=(uint64_t)value; return 1;
}
static int zero(const char *text, const char *name) {
    uint64_t value=UINT64_MAX; return field(text,name,&value) && !value;
}
static int balanced(const char *text, const char *created, const char *released) {
    uint64_t a=UINT64_MAX,b=0;
    return field(text,created,&a) && field(text,released,&b) && a==b;
}
int main(int argc, char **argv) {
    unsigned checks=0; int result=1; char output[2048],ledger[4096];
    fgo_device *device=NULL; fgo_stream *stream=NULL;
    if (argc!=2 || !owned_output(argv[1],output,sizeof output)) {
        fprintf(stderr,"Pass an existing owned output directory beneath build, without reparse paths\n"); return 1;
    }
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{diagnostic,NULL}};
    fgo_device_desc invalid=desc; invalid.width=0;
    CHECK(fgo_device_create(2,&invalid,&device)==FGO_INVALID && !device);
    CHECK(fgo_device_create(2,&desc,&device)==FGO_OK && device);
    fgo_vk_guest_environment initial={0},current={0};
    CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&initial)==FGO_OK);
    CHECK(initial.live_swapchain && initial.selected_present_mode==VK_PRESENT_MODE_FIFO_KHR);
    CHECK(fgo_device_stream_open(device,"guest-gl45",output,&stream)==FGO_OK && stream);
    fgo_stream_stats stats={0}; uint64_t answer=UINT64_MAX;
    fgo_stream_args args={{1},{0}};
    CHECK(fgo_stream_call(stream,"wglSwapIntervalEXT",&args,&answer)==FGO_OK && answer==1);
    answer=UINT64_MAX;
    CHECK(fgo_stream_call(stream,"wglSwapIntervalEXT",&args,&answer)==FGO_OK && answer==1);
    const int32_t unsupported[]={0,-1,2};
    for (unsigned i=0; i<sizeof unsupported/sizeof *unsupported; ++i) {
        args.i[0]=(uint32_t)unsupported[i]; answer=UINT64_MAX;
        CHECK(fgo_stream_call(stream,"wglSwapIntervalEXT",&args,&answer)==FGO_UNAVAILABLE && answer==0);
        CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&current)==FGO_OK &&
              current.live_swapchain==initial.live_swapchain &&
              current.selected_present_mode==initial.selected_present_mode && current.device==initial.device);
    }
    args.i[0]=1; answer=UINT64_MAX;
    CHECK(fgo_stream_call(stream,"wglSwapIntervalEXT",&args,&answer)==FGO_OK && answer==1);
    CHECK(fgo_stream_snapshot(stream,&stats)==FGO_OK && stats.calls==3 && stats.unavailable==3 &&
          !stats.errors && !stats.draws && !stats.presents);
    CHECK(fgo_stream_present(stream)==FGO_UNAVAILABLE);
    /* Both uniform representations retain the proven 256-byte contract.
       Failed binds must not publish an address range or modify the namespace. */
    fgo_id uniform=0;fgo_buffer_desc uniform_desc={1024,FGO_BUFFER_USAGE_UNIFORM|FGO_BUFFER_USAGE_ADDRESSABLE,1};
    fgo_buffer_address_info address={0};
    CHECK(fgo_buffer_create(device,&uniform_desc,&uniform)==FGO_OK);
    CHECK(fgo_buffer_address(device,uniform,&address)==FGO_OK&&!(address.address%256));
    CHECK(fgo_buffer_set_resident(device,uniform,FGO_RESIDENT_READ)==FGO_OK);
    args=(fgo_stream_args){{0x936f,0,address.address+257,512},{0}};
    CHECK(fgo_stream_call(stream,"glBufferAddressRangeNV",&args,&answer)==FGO_INVALID);
    CHECK(fgo_stream_snapshot(stream,&stats)==FGO_OK&&!stats.ranges_bound);
    args.i[2]=address.address+256;
    CHECK(fgo_stream_call(stream,"glBufferAddressRangeNV",&args,&answer)==FGO_OK);
    CHECK(fgo_stream_snapshot(stream,&stats)==FGO_OK&&stats.ranges_bound==1);
    args=(fgo_stream_args){{0x8a11,0,uniform,257,512},{0}};
    CHECK(fgo_stream_call(stream,"glBindBufferRange",&args,&answer)==FGO_INVALID);
    args.i[3]=256;CHECK(fgo_stream_call(stream,"glBindBufferRange",&args,&answer)==FGO_OK);
    args=(fgo_stream_args){{0x936f,0,0,0},{0}};
    CHECK(fgo_stream_call(stream,"glBufferAddressRangeNV",&args,&answer)==FGO_OK);
    CHECK(fgo_buffer_set_resident(device,uniform,FGO_RESIDENT_NONE)==FGO_OK);
    CHECK(fgo_resource_release(device,uniform)==FGO_OK);
    CHECK(fgo_stream_close(stream)==FGO_OK); stream=NULL;
    CHECK(read_ledger(output,"vk-resource-lifetime.json",ledger) && zero(ledger,"closeStatus") &&
          zero(ledger,"texturesLive") && zero(ledger,"samplersLive") && zero(ledger,"targetsLive") && zero(ledger,"pairsResident"));
    CHECK(balanced(ledger,"imagesAllocated","imagesReleased") && balanced(ledger,"viewsCreated","viewsReleased") &&
          balanced(ledger,"bufferViewsCreated","bufferViewsReleased") && balanced(ledger,"nativeSamplersCreated","nativeSamplersReleased") &&
          balanced(ledger,"framebuffersCreated","framebuffersReleased") && balanced(ledger,"deviceMemoriesAllocated","deviceMemoriesReleased") &&
          balanced(ledger,"defaultColorCreated","defaultColorReleased"));
    CHECK(read_ledger(output,"vk-pipeline-lifetime.json",ledger) && zero(ledger,"closeStatus") && zero(ledger,"live") &&
          balanced(ledger,"pipelineHandlesCreated","pipelineHandlesReleased") && balanced(ledger,"descriptorLayoutsCreated","descriptorLayoutsReleased") &&
          balanced(ledger,"pipelineLayoutsCreated","pipelineLayoutsReleased") && balanced(ledger,"cachesCreated","cachesReleased"));
    CHECK(read_ledger(output,"vk-query-lifetime.json",ledger) && zero(ledger,"closeStatus") && zero(ledger,"namesLive") && zero(ledger,"queriesLive") &&
          balanced(ledger,"queryPoolsCreated","queryPoolsReleased") && balanced(ledger,"commandPoolsCreated","commandPoolsReleased") &&
          balanced(ledger,"fencesCreated","fencesReleased") && balanced(ledger,"submissions","completed"));
    CHECK(read_ledger(output,"vk-draw-lifetime.json",ledger) && zero(ledger,"closeStatus") && zero(ledger,"requested") &&
          balanced(ledger,"submitted","completed") && balanced(ledger,"uniformBuffersCreated","uniformBuffersReleased"));
    CHECK(read_ledger(output,"vk-shader-lifetime.json",ledger) && zero(ledger,"closeStatus") && zero(ledger,"modulesLive") &&
          balanced(ledger,"modulesCreated","modulesDestroyed"));
    CHECK(fgo_device_drain(device)==FGO_OK); fgo_device_destroy(device); device=NULL;
    result=0;
    printf("PASS: %u checks; owned live FIFO swapchain interval1 policy, unsupported interval rejection, balanced close; no guest draw or presentation\n",checks);
failed:
    if (stream && fgo_stream_close(stream)!=FGO_OK) {
        fprintf(stderr,"Native stream completion unproven; ownership retained\n"); return 1;
    }
    if (device) fgo_device_destroy(device);
    return result;
}
