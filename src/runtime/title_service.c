#include "title_service.h"
#include <stdlib.h>
#include <string.h>

struct fgo_title_service { char cache[FGO_TITLE_CACHE_BYTES]; fgo_title_row *rows[3]; uint32_t counts[3]; };
struct fgo_title_profile_repository { fgo_arcade_storage storage; uint32_t schema,busy; uint64_t limit; };
static const char profile_key[]="title.profile";
static const uint8_t profile_magic[8]={'F','G','O','P','R','O','F','1'};
enum { PROFILE_HEADER=24 };
static void put32(uint8_t *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(uint8_t)(v>>(8*i));}
static void put64(uint8_t *p,uint64_t v){for(unsigned i=0;i<8;++i)p[i]=(uint8_t)(v>>(8*i));}
static uint32_t get32(const uint8_t *p){uint32_t v=0;for(unsigned i=0;i<4;++i)v|=(uint32_t)p[i]<<(8*i);return v;}
static uint64_t get64(const uint8_t *p){uint64_t v=0;for(unsigned i=0;i<8;++i)v|=(uint64_t)p[i]<<(8*i);return v;}
void fgo_title_service_close(fgo_title_service *s){
    if(!s)return;
    for(unsigned t=0;t<3;++t){if(s->rows[t])for(uint32_t i=0;i<s->counts[t];++i)free((void*)s->rows[t][i].data);free(s->rows[t]);}
    free(s);
}
fgo_status fgo_title_service_open(const fgo_title_desc *d,fgo_title_service **out){
    if(!out)return FGO_INVALID;*out=NULL;
    if(!d||d->interface_version!=FGO_TITLE_SERVICE_VERSION||d->catalog_schema!=1||!d->last_cache_load_time)return FGO_INVALID;
    size_t cache_bytes=0;for(;cache_bytes<FGO_TITLE_CACHE_BYTES&&d->last_cache_load_time[cache_bytes];++cache_bytes)
        if((unsigned char)d->last_cache_load_time[cache_bytes]<32||(unsigned char)d->last_cache_load_time[cache_bytes]>126)return FGO_INVALID;
    if(!cache_bytes||cache_bytes==FGO_TITLE_CACHE_BYTES)return FGO_INVALID;
    uint64_t total=0;
    for(unsigned t=0;t<3;++t){const fgo_title_table *table=&d->tables[t];
        if(!table->supplied)return FGO_UNAVAILABLE;
        if(table->supplied!=1||table->count>FGO_TITLE_TABLE_ROWS||(table->count&&!table->rows))return FGO_INVALID;
        uint64_t descriptors=(uint64_t)table->count*sizeof(fgo_title_row);
        if(descriptors>FGO_TITLE_CATALOG_BYTES-total)return FGO_INVALID;total+=descriptors;
        for(uint32_t i=0;i<table->count;++i){const fgo_title_row *row=&table->rows[i];
            if(!row->data||!row->bytes||row->bytes>FGO_TITLE_ROW_BYTES||row->bytes>FGO_TITLE_CATALOG_BYTES-total)return FGO_INVALID;
            total+=row->bytes;
        }
    }
    fgo_title_service *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;
    memcpy(s->cache,d->last_cache_load_time,cache_bytes+1);
    for(unsigned t=0;t<3;++t){s->counts[t]=d->tables[t].count;if(!s->counts[t])continue;
        s->rows[t]=calloc(s->counts[t],sizeof *s->rows[t]);if(!s->rows[t]){fgo_title_service_close(s);return FGO_UNAVAILABLE;}
        for(uint32_t i=0;i<s->counts[t];++i){uint32_t bytes=d->tables[t].rows[i].bytes;uint8_t *data=malloc(bytes);
            if(!data){fgo_title_service_close(s);return FGO_UNAVAILABLE;}
            memcpy(data,d->tables[t].rows[i].data,bytes);s->rows[t][i]=(fgo_title_row){data,bytes};
        }
    }
    *out=s;return FGO_OK;
}
fgo_status fgo_title_get_title_setting(const fgo_title_service *s,const fgo_title_setting_request *r,fgo_title_setting_response *out){
    if(!out)return FGO_INVALID;memset(out,0,sizeof *out);
    if(!s||!r)return FGO_INVALID;
    out->last_cache_load_time=s->cache;
    if(r->req_title_type<0||r->req_title_type>2){out->cmd_result=2;out->is_completed=1;return FGO_OK;}
    unsigned t=(unsigned)r->req_title_type;uint64_t offset=r->received_size<0?0:(uint64_t)r->received_size;
    uint32_t count=offset<s->counts[t]?s->counts[t]-(uint32_t)offset:0;
    if(count>FGO_TITLE_PAGE_ROWS)count=FGO_TITLE_PAGE_ROWS;
    fgo_title_list page={count?s->rows[t]+(size_t)offset:NULL,count};
    if(t==0)out->title_word_setting_list=page;else if(t==1)out->title_plate_setting_list=page;else out->title_integrated_setting_list=page;
    out->cmd_result=1;out->is_completed=offset>=s->counts[t]||count>=s->counts[t]-offset;
    return FGO_OK;
}
fgo_status fgo_title_dispatch(const fgo_title_service *s,const char *command,const fgo_title_setting_request *r,fgo_title_setting_response *out){
    if(!s||!command||!r||!out)return FGO_INVALID;
    if(strcmp(command,"get_title_setting"))return FGO_UNAVAILABLE;
    return fgo_title_get_title_setting(s,r,out);
}
fgo_status fgo_title_profile_open(const fgo_title_profile_desc *d,fgo_title_profile_repository **out){
    if(!out)return FGO_INVALID;*out=NULL;
    if(!d||d->interface_version!=1||!d->payload_schema||d->max_payload_bytes>FGO_TITLE_PROFILE_BYTES)return FGO_INVALID;
    if(!d->storage.read||!d->storage.write)return FGO_UNAVAILABLE;
    fgo_title_profile_repository *r=calloc(1,sizeof *r);if(!r)return FGO_UNAVAILABLE;
    r->storage=d->storage;r->schema=d->payload_schema;r->limit=d->max_payload_bytes?d->max_payload_bytes:FGO_TITLE_PROFILE_BYTES;
    *out=r;return FGO_OK;
}
fgo_status fgo_title_profile_save(fgo_title_profile_repository *r,const void *data,uint64_t bytes){
    if(!r||r->busy||(bytes&&!data)||bytes>r->limit)return FGO_INVALID;
    uint8_t *record=malloc((size_t)(PROFILE_HEADER+bytes));if(!record)return FGO_UNAVAILABLE;
    memcpy(record,profile_magic,8);put32(record+8,1);put32(record+12,r->schema);put64(record+16,bytes);
    if(bytes)memcpy(record+PROFILE_HEADER,data,(size_t)bytes);
    r->busy=1;fgo_status status=r->storage.write(r->storage.user,profile_key,record,PROFILE_HEADER+bytes);r->busy=0;
    free(record);return status;
}
fgo_status fgo_title_profile_load(fgo_title_profile_repository *r,void *out,uint64_t capacity,uint64_t *bytes){
    if(bytes)*bytes=0;if(!r||r->busy||!bytes||(capacity&&!out))return FGO_INVALID;
    uint8_t *record=malloc((size_t)(PROFILE_HEADER+r->limit));if(!record)return FGO_UNAVAILABLE;
    uint64_t size=0;r->busy=1;fgo_status status=r->storage.read(r->storage.user,profile_key,record,PROFILE_HEADER+r->limit,&size);r->busy=0;
    if(!status){
        if(size<PROFILE_HEADER||size>PROFILE_HEADER+r->limit||memcmp(record,profile_magic,8)||get32(record+8)!=1||get32(record+12)!=r->schema||get64(record+16)!=size-PROFILE_HEADER)status=FGO_IO_ERROR;
        else if(size-PROFILE_HEADER>capacity)status=FGO_INVALID;
        else{*bytes=size-PROFILE_HEADER;if(*bytes)memcpy(out,record+PROFILE_HEADER,(size_t)*bytes);}
    }
    free(record);return status;
}
fgo_status fgo_title_profile_close(fgo_title_profile_repository *r){if(!r||r->busy)return FGO_INVALID;free(r);return FGO_OK;}
