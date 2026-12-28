#include "arcade_service.h"
#include <stdlib.h>
#include <string.h>

struct fgo_arcade_service { fgo_arcade_service_api api; };

fgo_status fgo_credit_configuration_validate(const fgo_credit_configuration *c) {
    if(!c)return FGO_INVALID;
    if(!c->version)return (!c->coin_to_credit&&!c->free_play&&!c->game_cost)?FGO_OK:FGO_INVALID;
    if(c->version!=FGO_CREDIT_CONFIGURATION_VERSION||c->free_play>1||c->game_cost>9||
       (c->coin_to_credit!=1&&c->coin_to_credit!=2))return FGO_INVALID;
    return FGO_OK;
}

static const struct { const char *name; uint32_t klass; } SUBSYSTEMS[FGO_ARCADE_SUBSYSTEM_COUNT]={
    {"process",FGO_ARCADE_CLASS_LOCAL_SESSION},{"error",FGO_ARCADE_CLASS_LOCAL_SESSION},
    {"backup",FGO_ARCADE_CLASS_LOCAL_SESSION},{"board_io",FGO_ARCADE_CLASS_LOCAL_DEVICE},
    {"network",FGO_ARCADE_CLASS_NETWORK_SERVICE},{"usb_device",FGO_ARCADE_CLASS_LOCAL_DEVICE},
    {"usb_io",FGO_ARCADE_CLASS_LOCAL_DEVICE},{"credit",FGO_ARCADE_CLASS_LOCAL_SESSION},
    {"sequence",FGO_ARCADE_CLASS_LOCAL_SESSION},{"aime",FGO_ARCADE_CLASS_PROTECTED},
    {"allnet_accounting",FGO_ARCADE_CLASS_PROTECTED},{"abaas_log",FGO_ARCADE_CLASS_NETWORK_SERVICE},
    {"emoney",FGO_ARCADE_CLASS_PROTECTED},{"aime_pay",FGO_ARCADE_CLASS_PROTECTED},
    {"jvs",FGO_ARCADE_CLASS_LOCAL_DEVICE},{"can",FGO_ARCADE_CLASS_LOCAL_DEVICE},
    {"apm",FGO_ARCADE_CLASS_NETWORK_SERVICE}};
uint32_t fgo_arcade_subsystem_class(uint32_t subsystem) { return subsystem<FGO_ARCADE_SUBSYSTEM_COUNT?SUBSYSTEMS[subsystem].klass:0; }
const char *fgo_arcade_subsystem_name(uint32_t subsystem) { return subsystem<FGO_ARCADE_SUBSYSTEM_COUNT?SUBSYSTEMS[subsystem].name:NULL; }

fgo_status fgo_arcade_service_create(const fgo_arcade_service_api *api,fgo_arcade_service **out) {
    if(!api||!out||api->interface_version!=FGO_ARCADE_SERVICE_VERSION||!api->machine||!api->request||!api->stats||
       !api->backup_layout||!api->backup_read||!api->backup_write) return FGO_INVALID;
    fgo_arcade_service *service=calloc(1,sizeof *service);
    if(!service) return FGO_UNAVAILABLE;
    service->api=*api; *out=service; return FGO_OK;
}
fgo_status fgo_arcade_service_destroy(fgo_arcade_service *service) {
    if(!service) return FGO_INVALID;
    fgo_status status=service->api.destroy?service->api.destroy(service->api.user):FGO_OK;
    if(status) return status;
    free(service); return FGO_OK;
}
fgo_status fgo_arcade_service_machine(fgo_arcade_service *service,fgo_arcade_machine *out) {
    if(!service||!out) return FGO_INVALID;
    return service->api.machine(service->api.user,out);
}
fgo_status fgo_arcade_service_request(fgo_arcade_service *service,const fgo_arcade_request *request,fgo_arcade_reply *reply) {
    if(!service||!request||!reply||request->subsystem>=FGO_ARCADE_SUBSYSTEM_COUNT||
       request->info_bytes>FGO_ARCADE_INFO_BYTES||(request->info_bytes&&!request->info)) return FGO_INVALID;
    return service->api.request(service->api.user,request,reply);
}
fgo_status fgo_arcade_service_stats_get(fgo_arcade_service *service,fgo_arcade_service_stats *out) {
    if(!service||!out) return FGO_INVALID;
    return service->api.stats(service->api.user,out);
}

fgo_status fgo_arcade_service_start_parameters(fgo_arcade_service *service,const char *json,uint64_t bytes) {
    if(!service||!json||!bytes||bytes>FGO_ARCADE_START_PARAMETER_BYTES) return FGO_INVALID;
    return service->api.start_parameters?service->api.start_parameters(service->api.user,json,bytes):FGO_UNAVAILABLE;
}

fgo_status fgo_arcade_service_backup_layout(fgo_arcade_service *service,uint32_t *count,uint32_t sizes[FGO_ARCADE_BACKUP_RECORDS]) {
    if(!service||!count||!sizes) return FGO_INVALID;
    return service->api.backup_layout(service->api.user,count,sizes);
}
fgo_status fgo_arcade_service_backup_read(fgo_arcade_service *service,uint32_t index,void *out,uint32_t bytes) {
    if(!service||!out||!bytes||index>=FGO_ARCADE_BACKUP_RECORDS) return FGO_INVALID;
    return service->api.backup_read(service->api.user,index,out,bytes);
}
fgo_status fgo_arcade_service_backup_write(fgo_arcade_service *service,uint32_t index,const void *data,uint32_t bytes) {
    if(!service||!data||!bytes||index>=FGO_ARCADE_BACKUP_RECORDS) return FGO_INVALID;
    return service->api.backup_write(service->api.user,index,data,bytes);
}

/* ---- memory storage: the default when the host supplies none ---- */
enum { MEMORY_SLOTS=32 };
typedef struct { char key[FGO_ARCADE_KEY_BYTES]; uint8_t *data; uint64_t bytes; } memory_slot;
typedef struct { memory_slot slots[MEMORY_SLOTS]; } memory_store;
static int key_valid(const char *key) {
    if(!key||!key[0]) return 0;
    for(uint32_t i=0;i<FGO_ARCADE_KEY_BYTES;i++) {
        char c=key[i];
        if(!c) return 1;
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-')) return 0;
    }
    return 0;
}
static fgo_status memory_read(void *user,const char *key,void *out,uint64_t capacity,uint64_t *bytes) {
    memory_store *store=user;
    if(!key_valid(key)||!bytes||(capacity&&!out)) return FGO_INVALID;
    for(uint32_t i=0;i<MEMORY_SLOTS;i++) if(store->slots[i].data&&!strcmp(store->slots[i].key,key)) {
        if(store->slots[i].bytes>capacity) return FGO_INVALID;
        memcpy(out,store->slots[i].data,(size_t)store->slots[i].bytes); *bytes=store->slots[i].bytes; return FGO_OK;
    }
    return FGO_UNAVAILABLE;
}
static fgo_status memory_write(void *user,const char *key,const void *data,uint64_t bytes) {
    memory_store *store=user; memory_slot *slot=NULL;
    if(!key_valid(key)||(bytes&&!data)||bytes>(1u<<24)) return FGO_INVALID;
    for(uint32_t i=0;i<MEMORY_SLOTS;i++) if(store->slots[i].data&&!strcmp(store->slots[i].key,key)) slot=&store->slots[i];
    for(uint32_t i=0;i<MEMORY_SLOTS&&!slot;i++) if(!store->slots[i].data) slot=&store->slots[i];
    if(!slot) return FGO_UNAVAILABLE;
    uint8_t *copy=malloc(bytes?(size_t)bytes:1);
    if(!copy) return FGO_UNAVAILABLE;
    if(bytes) memcpy(copy,data,(size_t)bytes);
    free(slot->data); slot->data=copy; slot->bytes=bytes; strcpy(slot->key,key); return FGO_OK;
}

/* ---- local standalone backend ---- */
typedef struct {
    fgo_arcade_machine machine;
    fgo_arcade_storage storage;
    memory_store *memory;
    fgo_arcade_service_stats stats;
    char backup_id[8];
    uint32_t backup_count,backup_sizes[FGO_ARCADE_BACKUP_RECORDS];
    uint64_t (*monotonic_ns)(void *user); void *clock_user;
    uint64_t lan_search_started_ns;
} local_backend;
static int copy_text(char *out,size_t capacity,const char *text) {
    if(!text) { out[0]=0; return 1; }
    size_t n=strlen(text);
    if(n>=capacity) return 0;
    for(size_t i=0;i<n;i++) if((unsigned char)text[i]<0x20||(unsigned char)text[i]>0x7e) return 0;
    memcpy(out,text,n+1); return 1;
}
/* Server count as the reference service derives it: a server counts itself; a client that
   has found no server stays pending for the search time and then reports none. This backend
   has no LAN segment, so a client never finds one. */
static int32_t lan_server_count(const local_backend *b) {
    if(!b->machine.lan_install.configured||b->machine.lan_install.role==FGO_ARCADE_LAN_NONE) return FGO_ARCADE_LAN_COUNT_PENDING;
    if(b->machine.lan_install.role==FGO_ARCADE_LAN_SERVER) return 1;
    if(!b->monotonic_ns) return FGO_ARCADE_LAN_COUNT_PENDING;
    uint64_t now=b->monotonic_ns(b->clock_user);
    return now>=b->lan_search_started_ns&&now-b->lan_search_started_ns>(uint64_t)FGO_ARCADE_LAN_SEARCH_SECONDS*1000000000u?0:FGO_ARCADE_LAN_COUNT_PENDING;
}
static fgo_status local_machine(void *user,fgo_arcade_machine *out) {
    local_backend *b=user; *out=b->machine; out->lan_install.server_count=lan_server_count(b); return FGO_OK;
}
/* ---- start parameters: a strict reader for the two ordinary keys ---- */
typedef struct { const char *p,*end; } scan;
static void scan_space(scan *s) { while(s->p<s->end&&(*s->p==' '||*s->p=='\t'||*s->p=='\r'||*s->p=='\n')) s->p++; }
static int scan_string(scan *s,const char **text,size_t *chars) {
    if(s->p>=s->end||*s->p!='"') return 0;
    *text=++s->p;
    while(s->p<s->end&&*s->p!='"') { if((unsigned char)*s->p<0x20) return 0; if(*s->p=='\\'&&++s->p>=s->end) return 0; s->p++; }
    if(s->p>=s->end) return 0;
    *chars=(size_t)(s->p-*text); s->p++; return 1;
}
static int scan_value(scan *s) {
    const char *text; size_t chars; uint32_t depth=0;
    do {
        scan_space(s);
        if(s->p>=s->end) return 0;
        char c=*s->p;
        if(c=='"') { if(!scan_string(s,&text,&chars)) return 0; }
        else if(c=='{'||c=='[') { if(++depth>32) return 0; s->p++; }
        else if(c=='}'||c==']') { if(!depth) return 0; depth--; s->p++; }
        else if(c==','||c==':') { if(!depth) return 0; s->p++; }
        else { const char *from=s->p; while(s->p<s->end&&!strchr(" \t\r\n,:{}[]\"",*s->p)) s->p++; if(s->p==from) return 0; }
    } while(depth);
    return 1;
}
static int scan_literal(scan *s,const char *word) {
    size_t n=strlen(word);
    if((size_t)(s->end-s->p)<n||memcmp(s->p,word,n)) return 0;
    if((size_t)(s->end-s->p)>n&&!strchr(" \t\r\n,}",s->p[n])) return 0;
    s->p+=n; return 1;
}
/* Walks one object. section==NULL: the top level, looking for "lan_install". Otherwise the
   members of that section. Returns 0 on malformed text. */
static int scan_object(scan *s,int inside,uint32_t found[2],uint32_t value[2]) {
    scan_space(s);
    if(s->p>=s->end||*s->p!='{') return 0;
    s->p++; scan_space(s);
    if(s->p<s->end&&*s->p=='}') { s->p++; return 1; }
    for(;;) {
        const char *key; size_t chars;
        scan_space(s);
        if(!scan_string(s,&key,&chars)) return 0;
        scan_space(s);
        if(s->p>=s->end||*s->p!=':') return 0;
        s->p++; scan_space(s);
        int member=inside?(chars==6&&!memcmp(key,"enable",6)?0:chars==6&&!memcmp(key,"server",6)?1:-1):-1;
        if(!inside&&chars==11&&!memcmp(key,"lan_install",11)) { if(found[0]||found[1]||!scan_object(s,1,found,value)) return 0; found[0]|=2; }
        else if(member>=0) {
            if(found[member]&1) return 0;
            if(scan_literal(s,"true")) value[member]=1; else if(scan_literal(s,"false")) value[member]=0; else return 0;
            found[member]|=1;
        } else if(!scan_value(s)) return 0;
        scan_space(s);
        if(s->p>=s->end) return 0;
        if(*s->p=='}') { s->p++; return 1; }
        if(*s->p!=',') return 0;
        s->p++;
    }
}
static fgo_status local_start_parameters(void *user,const char *json,uint64_t bytes) {
    local_backend *b=user; scan s={json,json+bytes}; uint32_t found[2]={0,0},value[2]={0,0};
    int ok=scan_object(&s,0,found,value);
    if(ok) { scan_space(&s); ok=s.p==s.end; }
    /* A named section must state whether it is enabled; the role key only matters when it is. */
    if(ok&&(found[0]&2)&&!(found[0]&1)) ok=0;
    if(!ok) { b->stats.start_parameters_rejected++; return FGO_INVALID; }
    fgo_arcade_lan_install lan={1,FGO_ARCADE_LAN_NONE,0,FGO_ARCADE_LAN_COUNT_PENDING};
    if((found[0]&1)&&value[0]) lan.role=(found[1]&1)&&value[1]?FGO_ARCADE_LAN_SERVER:FGO_ARCADE_LAN_CLIENT;
    b->machine.lan_install=lan;
    b->lan_search_started_ns=b->monotonic_ns?b->monotonic_ns(b->clock_user):0;
    b->stats.start_parameters_accepted++; return FGO_OK;
}
/* Set-up parameter: record owner as 5 UTF-16LE units, 2 bytes of padding, u32 count, then {u32 device, u32 size} per record. */
static int backup_setup(local_backend *b,const uint8_t *info,uint32_t bytes) {
    if(bytes<16) return 0;
    char id[8]={0};
    for(uint32_t i=0;i<4;i++) {
        uint8_t lo=info[2*i],hi=info[2*i+1];
        if(hi||!lo) break;
        if(!((lo>='A'&&lo<='Z')||(lo>='0'&&lo<='9'))) return 0;
        id[i]=(char)(lo>='A'&&lo<='Z'?lo+32:lo);
    }
    uint32_t count; memcpy(&count,info+12,4);
    if(!id[0]||!count||count>FGO_ARCADE_BACKUP_RECORDS||bytes<16+8*count) return 0;
    uint32_t sizes[FGO_ARCADE_BACKUP_RECORDS];
    for(uint32_t i=0;i<count;i++) { memcpy(&sizes[i],info+16+8*i+4,4); if(!sizes[i]||sizes[i]>(1u<<20)) return 0; }
    memcpy(b->backup_id,id,sizeof id); b->backup_count=count; memcpy(b->backup_sizes,sizes,4*count);
    b->stats.backup_records=count; b->machine.backup_alive=1; return 1;
}
static int backup_key(const local_backend *b,uint32_t index,char key[FGO_ARCADE_KEY_BYTES]) {
    if(!b->backup_count||index>=b->backup_count) return 0;
    key[0]=0; strcat(key,"backup."); strcat(key,b->backup_id);
    size_t n=strlen(key); key[n]='.'; key[n+1]=(char)('0'+index/10); key[n+2]=(char)('0'+index%10); key[n+3]=0; return 1;
}
static fgo_status local_backup_layout(void *user,uint32_t *count,uint32_t sizes[FGO_ARCADE_BACKUP_RECORDS]) {
    local_backend *b=user; *count=b->backup_count; memcpy(sizes,b->backup_sizes,sizeof b->backup_sizes); return b->backup_count?FGO_OK:FGO_UNAVAILABLE;
}
static fgo_status local_backup_read(void *user,uint32_t index,void *out,uint32_t bytes) {
    local_backend *b=user; char key[FGO_ARCADE_KEY_BYTES]; uint64_t got=0;
    if(!backup_key(b,index,key)||bytes!=b->backup_sizes[index]) return FGO_INVALID;
    b->stats.storage_reads++;
    /* A record of another size is a record of another layout: absent, never partially applied. */
    uint8_t *copy=malloc(bytes); if(!copy) return FGO_UNAVAILABLE;
    fgo_status status=b->storage.read(b->storage.user,key,copy,bytes,&got);
    if(status==FGO_OK&&got==bytes) { memcpy(out,copy,bytes); b->stats.backup_records_restored++; }
    else if(status==FGO_OK) status=FGO_UNAVAILABLE;
    free(copy); return status;
}
static fgo_status local_backup_write(void *user,uint32_t index,const void *data,uint32_t bytes) {
    local_backend *b=user; char key[FGO_ARCADE_KEY_BYTES];
    if(!backup_key(b,index,key)||bytes!=b->backup_sizes[index]) return FGO_INVALID;
    b->stats.storage_writes++;
    return b->storage.write(b->storage.user,key,data,bytes);
}
static fgo_status local_request(void *user,const fgo_arcade_request *request,fgo_arcade_reply *reply) {
    local_backend *b=user;
    if(fgo_arcade_subsystem_class(request->subsystem)==FGO_ARCADE_CLASS_PROTECTED) {
        /* Never answered: no authentication, accounting, payment or identity result is produced here. */
        b->stats.requests_protected_refused++; return FGO_UNAVAILABLE;
    }
    if(request->subsystem==FGO_ARCADE_ERROR&&request->task==FGO_ARCADE_ERROR_TASK_SET) {
        if(request->info_bytes!=4)return FGO_INVALID;
        if(b->stats.errors_recorded==UINT64_MAX)return FGO_UNAVAILABLE;
        uint32_t number=(uint32_t)request->info[0]|(uint32_t)request->info[1]<<8;
        uint32_t sub_number=(uint32_t)request->info[2]|(uint32_t)request->info[3]<<8;
        if(!number||sub_number>999)return FGO_INVALID;
        b->stats.last_error_number=number;b->stats.last_error_sub_number=sub_number;
        ++b->stats.errors_recorded; /* process-owned diagnostic state, not a cleared error */
        reply->succeeded=1;++b->stats.requests_served;return FGO_OK;
    }
    if(request->subsystem==FGO_ARCADE_PROCESS&&request->task==FGO_ARCADE_PROCESS_TASK_REGISTER_GAME&&request->info_bytes>=4) {
        /* The game names its own process to the service. Nothing is supervised here: it is recorded. */
        memcpy(&b->stats.game_process_id,request->info,4); b->stats.game_process_registered=1;
        reply->succeeded=1; b->stats.requests_served++; return FGO_OK;
    }
    if(request->subsystem==FGO_ARCADE_PROCESS&&request->task==FGO_ARCADE_PROCESS_TASK_EXIT&&request->info_bytes>=4) {
        /* Nothing is terminated or started by this service: the announcement is recorded. */
        memcpy(&b->stats.game_exit_next,request->info,4); b->stats.game_exit_announced=1;
        reply->succeeded=1; b->stats.requests_served++; return FGO_OK;
    }
    if(request->subsystem==FGO_ARCADE_SEQUENCE&&b->machine.play_session&&request->info_bytes>=4&&(request->task==1||request->task==3)) {
        /* Session lifecycle of the game's own SequenceCtrl: task 1 begin, task 3 end, param = 0x30 bytes whose first u32 is the
           player index. A begin for a player that plays, an end for one that does not, or an index out of range fail (the client
           has already checked the same things). Nothing is accounted: no handle, no Aime id, no cost is recorded or answered. */
        const uint32_t index=(uint32_t)request->info[0]|(uint32_t)request->info[1]<<8|(uint32_t)request->info[2]<<16|(uint32_t)request->info[3]<<24;
        uint32_t ok=0;
        if(index<b->machine.player_count&&index<4) {
            if(request->task==1&&!b->machine.playing[index]) { b->machine.playing[index]=1; ++b->stats.play_begins; ok=1; }
            else if(request->task==3&&b->machine.playing[index]) { b->machine.playing[index]=0; ++b->stats.play_ends; ok=1; }
        }
        if(!ok) ++b->stats.play_refused;
        reply->succeeded=ok; b->stats.requests_served++; return FGO_OK;
    }
    if(request->subsystem==FGO_ARCADE_CREDIT&&b->machine.credit_unit&&request->task==2&&request->info_bytes>=8) {
        /* CreditCtrl::payGameCost (0x10527d0): param = {u32 player index, u16 game cost index, u16 count}. Operator free play:
           the client library asks for no credit (isGameCostEnough is true whatever the player holds), so the cost is waived
           and the request is acknowledged. Nothing is deducted, counted or recorded as paid; the same range checks as the
           client's are repeated and a request outside them fails. */
        const uint32_t index=(uint32_t)request->info[0]|(uint32_t)request->info[1]<<8|(uint32_t)request->info[2]<<16|(uint32_t)request->info[3]<<24;
        const uint32_t cost=(uint32_t)request->info[4]|(uint32_t)request->info[5]<<8,count=(uint32_t)request->info[6]|(uint32_t)request->info[7]<<8;
        const uint32_t ok=b->machine.credit_configuration.free_play==1&&index<b->machine.player_count&&cost<8&&count>=1&&count<=99;
        if(ok) ++b->stats.free_play_admissions; else ++b->stats.free_play_refused;
        reply->succeeded=ok; b->stats.requests_served++; return FGO_OK;
    }
    if(request->subsystem==FGO_ARCADE_BACKUP&&request->task==FGO_ARCADE_BACKUP_TASK_SETUP) {
        reply->succeeded=backup_setup(b,request->info,request->info_bytes)?1u:0u; b->stats.requests_served++; return FGO_OK;
    }
    if(request->subsystem==FGO_ARCADE_BACKUP&&request->task==FGO_ARCADE_BACKUP_TASK_WRITE) {
        /* The records named by this request were already handed over through backup_write and are durable. */
        reply->succeeded=b->backup_count?1u:0u; b->stats.requests_served++; return FGO_OK;
    }
    b->stats.requests_unserved++; return FGO_UNAVAILABLE;
}
static fgo_status local_stats(void *user,fgo_arcade_service_stats *out) { local_backend *b=user; *out=b->stats; return FGO_OK; }
static fgo_status local_destroy(void *user) {
    local_backend *b=user;
    if(b->memory) { for(uint32_t i=0;i<MEMORY_SLOTS;i++) free(b->memory->slots[i].data); free(b->memory); }
    free(b); return FGO_OK;
}
fgo_status fgo_arcade_local_create(const fgo_arcade_local_desc *desc,fgo_arcade_service **out) {
    if(!desc||!out||desc->interface_version!=FGO_ARCADE_SERVICE_VERSION||!desc->boot_clock||
       !desc->player_count||desc->player_count>4||!desc->display_width||!desc->display_height||
       (!desc->storage.read)!=(!desc->storage.write)) return FGO_INVALID;
    local_backend *b=calloc(1,sizeof *b);
    if(!b) return FGO_UNAVAILABLE;
    if(fgo_credit_configuration_validate(&desc->credit_configuration)){free(b);return FGO_INVALID;}
    b->machine.credit_configuration=desc->credit_configuration;
    if(!copy_text(b->machine.language,sizeof b->machine.language,desc->language)||
       !copy_text(b->machine.game_id,sizeof b->machine.game_id,desc->game_id)) { free(b); return FGO_INVALID; }
    b->machine.ready=1; b->machine.boot_clock=desc->boot_clock; b->machine.player_count=desc->player_count;
    b->machine.play_session=desc->local_play_session==1;
    if(desc->local_free_play>1||(desc->local_free_play&&desc->credit_configuration.free_play!=1)) { free(b); return FGO_INVALID; }
    b->machine.credit_unit=desc->local_free_play;
    fgo_network_state_desc network={FGO_NETWORK_STATE_VERSION,FGO_NETWORK_OFFLINE,NULL};
    if(desc->network.version) network=desc->network;
    if(fgo_network_state_configure(&network,&b->machine.network)){free(b);return FGO_INVALID;}
    b->machine.display_count=1; b->machine.display[0].width=desc->display_width; b->machine.display[0].height=desc->display_height;
    b->storage=desc->storage; b->monotonic_ns=desc->monotonic_ns; b->clock_user=desc->clock_user;
    b->machine.lan_install.server_count=FGO_ARCADE_LAN_COUNT_PENDING;
    if(!b->storage.read) {
        b->memory=calloc(1,sizeof *b->memory);
        if(!b->memory) { free(b); return FGO_UNAVAILABLE; }
        b->storage=(fgo_arcade_storage){b->memory,memory_read,memory_write};
    }
    fgo_arcade_service_api api={FGO_ARCADE_SERVICE_VERSION,b,local_machine,local_request,local_stats,local_backup_layout,local_backup_read,local_backup_write,local_destroy,local_start_parameters};
    fgo_status status=fgo_arcade_service_create(&api,out);
    if(status) local_destroy(b);
    return status;
}
