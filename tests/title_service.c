#include "title_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"title service line%d: %s\n",__LINE__,#x);return 1;}++checks;}while(0)
/* FIXTURE/DIRECT DISPATCH only. Every catalog row/payload is self-authored.
   This storage callback atomically changes its complete in-memory slot, or
   rejects without changing it. It makes no filesystem crash-durability claim. */
typedef struct { uint8_t record[128];uint64_t bytes;unsigned writes,reads,fail,reentry;
                 fgo_title_profile_repository *repo; } fixture_store;
static fgo_status read_slot(void *user,const char *key,void *out,uint64_t capacity,uint64_t *bytes){
    fixture_store *s=user;++s->reads;
    if(strcmp(key,"title.profile"))return FGO_INVALID;
    if(!s->bytes)return FGO_UNAVAILABLE;
    if(s->bytes>capacity)return FGO_INVALID;
    memcpy(out,s->record,(size_t)s->bytes);*bytes=s->bytes;return FGO_OK;
}
static fgo_status write_slot(void *user,const char *key,const void *data,uint64_t bytes){
    fixture_store *s=user;++s->writes;
    if(strcmp(key,"title.profile")||bytes>sizeof s->record)return FGO_INVALID;
    if(s->reentry){uint64_t read_bytes=0;uint8_t output[8];
        if(fgo_title_profile_save(s->repo,"x",1)!=FGO_INVALID||
           fgo_title_profile_load(s->repo,output,sizeof output,&read_bytes)!=FGO_INVALID||
           fgo_title_profile_close(s->repo)!=FGO_INVALID)return FGO_DRIVER_ERROR;
    }
    if(s->fail)return FGO_IO_ERROR;
    memcpy(s->record,data,(size_t)bytes);s->bytes=bytes;return FGO_OK;
}
int main(void){
    unsigned checks=0;fgo_title_service *service=NULL;fgo_title_desc desc={0};
    uint8_t payload[1001][4];fgo_title_row rows[1001];
    for(unsigned i=0;i<1001;++i){payload[i][0]=(uint8_t)i;payload[i][1]=(uint8_t)(i>>8);payload[i][2]=0;payload[i][3]=0x5a;rows[i]=(fgo_title_row){payload[i],4};}
    uint8_t plate_bytes[]={0,0xff,0x42};fgo_title_row plate={plate_bytes,sizeof plate_bytes};
    char cache[]="2000-01-01T00:00:00+00:00";
    desc.interface_version=1;desc.catalog_schema=1;desc.last_cache_load_time=cache;
    desc.tables[0]=(fgo_title_table){1,1001,rows};desc.tables[1]=(fgo_title_table){1,1,&plate};desc.tables[2]=(fgo_title_table){1,0,NULL};
    CHECK(fgo_title_service_open(&desc,&service)==FGO_OK&&service);
    /* Caller data/descriptor mutation cannot change the immutable catalog. */
    payload[0][0]=0xff;plate_bytes[0]=0x77;cache[0]='9';rows[1].data=NULL;
    fgo_title_setting_response out={0};fgo_title_setting_request request={0,-123};
    memset(&out,0xa5,sizeof out);fgo_title_setting_response untouched=out;
    CHECK(fgo_title_dispatch(service,"unsupported_command",&request,&out)==FGO_UNAVAILABLE&&!memcmp(&out,&untouched,sizeof out));
    CHECK(fgo_title_dispatch(service,"get_title_setting",&request,&out)==FGO_OK&&out.cmd_result==1&&out.title_word_setting_list.count==500);
    CHECK(fgo_title_get_title_setting(service,&request,&out)==FGO_OK&&out.cmd_result==1&&!out.is_completed);
    CHECK(out.title_word_setting_list.count==500&&!out.title_plate_setting_list.count&&!out.title_integrated_setting_list.count);
    CHECK(out.title_word_setting_list.rows[0].data[0]==0&&out.title_word_setting_list.rows[1].data[0]==1&&!strcmp(out.last_cache_load_time,"2000-01-01T00:00:00+00:00"));
    const fgo_title_row *first_page=out.title_word_setting_list.rows;
    request.received_size=500;CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.title_word_setting_list.count==500&&!out.is_completed);
    CHECK(out.title_word_setting_list.rows[0].data[0]==(uint8_t)500&&out.title_word_setting_list.rows[0].data[1]==1);
    request.received_size=1000;CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.title_word_setting_list.count==1&&out.is_completed);
    CHECK(out.title_word_setting_list.rows[0].data[0]==(uint8_t)1000&&out.title_word_setting_list.rows[0].data[1]==3);
    request.received_size=1001;CHECK(!fgo_title_get_title_setting(service,&request,&out)&&!out.title_word_setting_list.count&&!out.title_word_setting_list.rows&&out.is_completed);
    request.received_size=INT64_MAX;CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.is_completed&&!out.title_word_setting_list.count);
    request=(fgo_title_setting_request){1,0};CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.title_plate_setting_list.count==1&&out.is_completed&&!out.title_word_setting_list.count&&!out.title_integrated_setting_list.count);
    CHECK(out.title_plate_setting_list.rows[0].bytes==3&&out.title_plate_setting_list.rows[0].data[0]==0&&out.title_plate_setting_list.rows[0].data[1]==0xff);
    CHECK(first_page[0].data[0]==0);/* borrowed prior view remains stable */
    request=(fgo_title_setting_request){2,0};CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.cmd_result==1&&out.is_completed&&!out.title_word_setting_list.count&&!out.title_plate_setting_list.count&&!out.title_integrated_setting_list.count);
    for(int i=-1;i<=3;i+=4){request.req_title_type=i;CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.cmd_result==2&&out.is_completed&&!out.title_word_setting_list.rows&&!out.title_plate_setting_list.rows&&!out.title_integrated_setting_list.rows);}
    CHECK(fgo_title_get_title_setting(service,NULL,&out)==FGO_INVALID&&!out.cmd_result&&!out.last_cache_load_time);
    fgo_title_service_close(service);service=NULL;
    rows[1].data=payload[1];desc.last_cache_load_time="2000-01-01T00:00:00+00:00";
    fgo_title_desc bad=desc;bad.tables[2].supplied=0;CHECK(fgo_title_service_open(&bad,&service)==FGO_UNAVAILABLE&&!service);
    bad=desc;bad.catalog_schema=2;CHECK(fgo_title_service_open(&bad,&service)==FGO_INVALID&&!service);
    bad=desc;bad.last_cache_load_time="";CHECK(fgo_title_service_open(&bad,&service)==FGO_INVALID);
    bad=desc;bad.last_cache_load_time="bad\nmetadata";CHECK(fgo_title_service_open(&bad,&service)==FGO_INVALID);
    bad=desc;bad.tables[0].count=FGO_TITLE_TABLE_ROWS+1;CHECK(fgo_title_service_open(&bad,&service)==FGO_INVALID);
    bad=desc;bad.tables[0].rows=NULL;CHECK(fgo_title_service_open(&bad,&service)==FGO_INVALID);
    rows[0].bytes=FGO_TITLE_ROW_BYTES+1;CHECK(fgo_title_service_open(&desc,&service)==FGO_INVALID);rows[0].bytes=4;
    rows[0].data=NULL;CHECK(fgo_title_service_open(&desc,&service)==FGO_INVALID);rows[0].data=payload[0];
    desc.tables[0]=(fgo_title_table){1,0,NULL};desc.tables[1]=(fgo_title_table){1,0,NULL};
    CHECK(!fgo_title_service_open(&desc,&service));request=(fgo_title_setting_request){0,0};CHECK(!fgo_title_get_title_setting(service,&request,&out)&&out.cmd_result==1&&out.is_completed);fgo_title_service_close(service);

    fixture_store store={0};fgo_title_profile_repository *repo=NULL;
    fgo_title_profile_desc profile={1,7,64,{&store,read_slot,write_slot}};
    CHECK(!fgo_title_profile_open(&profile,&repo));store.repo=repo;
    uint8_t loaded[64];memset(loaded,0xa5,sizeof loaded);uint64_t bytes=99;
    CHECK(fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)==FGO_UNAVAILABLE&&!bytes&&loaded[0]==0xa5);
    const uint8_t aggregate[]={0,0x5a,0xff,1};store.reentry=1;
    CHECK(!fgo_title_profile_save(repo,aggregate,sizeof aggregate));store.reentry=0;
    CHECK(!fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)&&bytes==sizeof aggregate&&!memcmp(loaded,aggregate,sizeof aggregate));
    store.fail=1;CHECK(fgo_title_profile_save(repo,"changed",7)==FGO_IO_ERROR);store.fail=0;
    CHECK(!fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)&&bytes==sizeof aggregate&&!memcmp(loaded,aggregate,sizeof aggregate));
    memset(loaded,0xa5,sizeof loaded);CHECK(fgo_title_profile_load(repo,loaded,1,&bytes)==FGO_INVALID&&!bytes&&loaded[0]==0xa5);
    uint8_t saved[128];memcpy(saved,store.record,sizeof saved);uint64_t size=store.bytes;
    store.record[8]=2;CHECK(fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)==FGO_IO_ERROR&&!bytes&&loaded[0]==0xa5);memcpy(store.record,saved,sizeof saved);
    store.record[12]=8;CHECK(fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)==FGO_IO_ERROR);memcpy(store.record,saved,sizeof saved);
    store.record[16]=9;CHECK(fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)==FGO_IO_ERROR);memcpy(store.record,saved,sizeof saved);
    store.bytes=23;CHECK(fgo_title_profile_load(repo,loaded,sizeof loaded,&bytes)==FGO_IO_ERROR);store.bytes=size;
    CHECK(fgo_title_profile_save(repo,loaded,65)==FGO_INVALID);
    CHECK(!fgo_title_profile_save(repo,NULL,0));CHECK(!fgo_title_profile_load(repo,NULL,0,&bytes)&&!bytes);
    CHECK(!fgo_title_profile_close(repo));repo=NULL;
    profile.storage.write=NULL;CHECK(fgo_title_profile_open(&profile,&repo)==FGO_UNAVAILABLE&&!repo);
    profile.storage.write=write_slot;profile.payload_schema=0;CHECK(fgo_title_profile_open(&profile,&repo)==FGO_INVALID);
    printf("PASS %u owned title pagination/profile aggregate checks; direct dispatch FIXTURE, no guest wire hook\n",checks);return 0;
}
