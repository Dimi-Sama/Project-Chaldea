#include "runtime.h"
#include "arcade_storage.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"native save check %d: %s\n",__LINE__,#x);return 1;}}while(0)
static fgo_status read_file(void *u,const char *p,void *o,uint64_t c,uint64_t *n){fgo_status s=fgo_runtime_save_read(u,p,o,c,n);if(s&&s!=FGO_UNAVAILABLE)fprintf(stderr,"save read %s status %u\n",p,s);return s;}
static fgo_status replace(void *u,const char *p,const void *d,uint64_t n){fgo_status s=fgo_runtime_save_replace(u,p,d,n);if(s)fprintf(stderr,"save replace %s status %u\n",p,s);return s;}
int main(int argc,char **argv){
    if(argc!=3)return 2;
    fgo_runtime_desc d={0};d.data_root_utf8=argv[1];d.writable_root_utf8=argv[2];d.startup_timeout_ns=1000000000;fgo_runtime_config_default(&d.config);d.config.backend=0;
    fgo_runtime *runtime=NULL;CHECK(fgo_runtime_create(&d,&runtime)==FGO_OK);
    fgo_arcade_durable_desc sd={1,1,"native",0,{1,runtime,read_file,replace}};
    fgo_arcade_durable_storage *owner=NULL;fgo_arcade_storage storage={0};
    CHECK(fgo_arcade_durable_create(&sd,&owner,&storage)==FGO_OK);
    uint8_t pattern[256],out[256];uint64_t count=77;memset(out,0xaa,sizeof out);
    /* Use an explicit fresh fixture output for the missing/recovery assertions. */
    CHECK(storage.read(storage.user,"fresh",out,sizeof out,&count)==FGO_UNAVAILABLE&&count==77&&out[0]==0xaa);
    for(unsigned i=0;i<256;++i)pattern[i]=(uint8_t)(i^0x5a);
    CHECK(storage.write(storage.user,"fresh",pattern,sizeof pattern)==FGO_OK);
    pattern[0]=0x55;CHECK(storage.write(storage.user,"fresh",pattern,sizeof pattern)==FGO_OK);
    CHECK(fgo_arcade_durable_destroy(owner)==FGO_OK);
    CHECK(fgo_arcade_durable_create(&sd,&owner,&storage)==FGO_OK);
    CHECK(storage.read(storage.user,"fresh",out,sizeof out,&count)==FGO_OK&&count==256&&!memcmp(pattern,out,256));
    /* A deliberately torn newest fixture generation must recover the old one. */
    CHECK(fgo_runtime_write(runtime,FGO_ROOT_STATE,"arcade/native/blob.fresh.1.fgs","torn",4)==FGO_OK);
    CHECK(storage.read(storage.user,"fresh",out,sizeof out,&count)==FGO_OK&&out[0]==0x5a);
    fgo_arcade_durable_stats stats={0};CHECK(fgo_arcade_durable_stats_get(owner,&stats)==FGO_OK&&stats.recovered==1);
    CHECK(storage.write(storage.user,"../escape",pattern,256)==FGO_INVALID);
    CHECK(fgo_runtime_save_replace(runtime,"../escape",pattern,256)==FGO_INVALID);
    /* Twelve synthetic blobs persist under the same interface as backup records. */
    for(unsigned i=0;i<12;++i){char key[32];snprintf(key,sizeof key,"record.%02u",i);pattern[0]=(uint8_t)i;CHECK(storage.write(storage.user,key,pattern,256)==FGO_OK);}
    CHECK(fgo_arcade_durable_destroy(owner)==FGO_OK);CHECK(fgo_arcade_durable_create(&sd,&owner,&storage)==FGO_OK);
    for(unsigned i=0;i<12;++i){char key[32];snprintf(key,sizeof key,"record.%02u",i);CHECK(storage.read(storage.user,key,out,256,&count)==FGO_OK&&out[0]==i&&count==256);}
    CHECK(fgo_arcade_durable_destroy(owner)==FGO_OK&&fgo_runtime_destroy(runtime)==FGO_OK);
    puts("FIXTURE native save: flush/atomic replace, reopen, 12 blobs, torn-slot recovery, containment PASS");return 0;
}
