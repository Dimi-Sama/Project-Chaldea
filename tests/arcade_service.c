#include "arcade_service.h"
#include "arcade_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"arcade service line %d: %s\n",__LINE__,#x); return 1; } } while(0)

/* FIXTURE: owned synthetic request blocks. No game data, no original process. */
static unsigned notes;
static char last_note[400];
static void note(void *user,const char *text) { (void)user; notes++; snprintf(last_note,sizeof last_note,"%s",text); }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return v; }
static uint64_t rd64(const uint8_t *p) { uint64_t v; memcpy(&v,p,8); return v; }
static void wr32(uint8_t *p,uint32_t v) { memcpy(p,&v,4); }

/* Host storage stand-in: two fixed slots, counts calls. */
typedef struct { char key[2][FGO_ARCADE_KEY_BYTES]; uint8_t data[2][64]; uint64_t bytes[2]; unsigned reads,writes; } host_store;
static fgo_status host_read(void *user,const char *key,void *out,uint64_t capacity,uint64_t *bytes) {
    host_store *s=user; s->reads++;
    for(int i=0;i<2;i++) if(s->key[i][0]&&!strcmp(s->key[i],key)) { if(s->bytes[i]>capacity) return FGO_INVALID; memcpy(out,s->data[i],(size_t)s->bytes[i]); *bytes=s->bytes[i]; return FGO_OK; }
    return FGO_UNAVAILABLE;
}
static fgo_status host_write(void *user,const char *key,const void *data,uint64_t bytes) {
    host_store *s=user; s->writes++;
    if(bytes>64) return FGO_INVALID;
    for(int i=0;i<2;i++) if(!s->key[i][0]||!strcmp(s->key[i],key)) { snprintf(s->key[i],sizeof s->key[i],"%s",key); memcpy(s->data[i],data,(size_t)bytes); s->bytes[i]=bytes; return FGO_OK; }
    return FGO_UNAVAILABLE;
}

static uint64_t test_clock(void *user) { return *(uint64_t*)user; }
static fgo_status bare_machine(void *user,fgo_arcade_machine *out) { (void)user; memset(out,0,sizeof *out); return FGO_OK; }
static fgo_status bare_request(void *user,const fgo_arcade_request *request,fgo_arcade_reply *reply) { (void)user; (void)request; (void)reply; return FGO_UNAVAILABLE; }
static fgo_status bare_stats(void *user,fgo_arcade_service_stats *out) { (void)user; memset(out,0,sizeof *out); return FGO_OK; }
static fgo_status bare_layout(void *user,uint32_t *count,uint32_t sizes[FGO_ARCADE_BACKUP_RECORDS]) { (void)user; (void)sizes; *count=0; return FGO_UNAVAILABLE; }
static fgo_status bare_record_read(void *user,uint32_t index,void *out,uint32_t bytes) { (void)user; (void)index; (void)out; (void)bytes; return FGO_UNAVAILABLE; }
static fgo_status bare_record_write(void *user,uint32_t index,const void *data,uint32_t bytes) { (void)user; (void)index; (void)data; (void)bytes; return FGO_UNAVAILABLE; }

int main(void) {
    /* Classes: no protected subsystem is local or ordinary. */
    CHECK(fgo_arcade_subsystem_class(FGO_ARCADE_PROCESS)==FGO_ARCADE_CLASS_LOCAL_SESSION);
    CHECK(fgo_arcade_subsystem_class(FGO_ARCADE_USB_IO)==FGO_ARCADE_CLASS_LOCAL_DEVICE);
    CHECK(fgo_arcade_subsystem_class(FGO_ARCADE_NETWORK)==FGO_ARCADE_CLASS_NETWORK_SERVICE);
    for(uint32_t s=0;s<FGO_ARCADE_SUBSYSTEM_COUNT;s++) CHECK(fgo_arcade_subsystem_name(s)&&fgo_arcade_subsystem_class(s)>=1&&fgo_arcade_subsystem_class(s)<=5);
    const uint32_t protected_set[]={FGO_ARCADE_AIME,FGO_ARCADE_ALLNET_ACCOUNTING,FGO_ARCADE_EMONEY,FGO_ARCADE_AIME_PAY};
    for(unsigned i=0;i<4;i++) CHECK(fgo_arcade_subsystem_class(protected_set[i])==FGO_ARCADE_CLASS_PROTECTED);
    CHECK(!fgo_arcade_subsystem_class(FGO_ARCADE_SUBSYSTEM_COUNT)&&!fgo_arcade_subsystem_name(FGO_ARCADE_SUBSYSTEM_COUNT));

    /* Creation contract. */
    fgo_arcade_service *service=(fgo_arcade_service *)(uintptr_t)1;
    fgo_arcade_local_desc desc={FGO_ARCADE_SERVICE_VERSION,0x1234,1,"","SDEJ",1920,1080,{0}};
    CHECK(fgo_arcade_local_create(NULL,&service)==FGO_INVALID&&fgo_arcade_local_create(&desc,NULL)==FGO_INVALID);
    desc.boot_clock=0; CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.boot_clock=0x1234;
    desc.player_count=0; CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.player_count=5;
    CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.player_count=1;
    desc.game_id="TOOLONGID"; CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.game_id="SD\nJ";
    CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.game_id="SDEJ";
    desc.display_width=0; CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.display_width=1920;
    desc.interface_version=2; CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID); desc.interface_version=1;
    host_store store={0}; desc.storage=(fgo_arcade_storage){&store,host_read,NULL};
    CHECK(fgo_arcade_local_create(&desc,&service)==FGO_INVALID);
    desc.storage=(fgo_arcade_storage){&store,host_read,host_write};
    CHECK(fgo_arcade_local_create(&desc,&service)==FGO_OK);

    /* Snapshot: ready, configuration as given, nothing protected available. */
    fgo_arcade_machine machine; memset(&machine,0x55,sizeof machine);
    CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK);
    CHECK(machine.ready==1&&machine.boot_clock==0x1234&&machine.player_count==1&&!strcmp(machine.game_id,"SDEJ")&&!machine.language[0]);
    CHECK(machine.display_count==1&&machine.display[0].width==1920&&machine.display[0].height==1080);
    CHECK(!machine.machine_identity_available&&!machine.network_authentication_available);
    CHECK(fgo_arcade_service_machine(service,NULL)==FGO_INVALID&&fgo_arcade_service_machine(NULL,&machine)==FGO_INVALID);

    /* Requests through the typed interface. */
    uint8_t pid[4]={0xe4,0x9c,0,0}; fgo_arcade_reply reply={7};
    fgo_arcade_request request={FGO_ARCADE_PROCESS,FGO_ARCADE_PROCESS_TASK_REGISTER_GAME,pid,4};
    CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_OK&&reply.succeeded==1);
    request.task=FGO_ARCADE_PROCESS_TASK_EXIT; reply.succeeded=7; CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_OK&&reply.succeeded==1);
    request.task=99; reply.succeeded=7; CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_UNAVAILABLE&&reply.succeeded==7);
    for(unsigned i=0;i<4;i++) for(uint32_t task=0;task<8;task++) {
        request=(fgo_arcade_request){protected_set[i],task,pid,4}; reply.succeeded=7;
        CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_UNAVAILABLE&&reply.succeeded==7);
    }
    request=(fgo_arcade_request){FGO_ARCADE_SUBSYSTEM_COUNT,0,pid,4}; CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_INVALID);
    request=(fgo_arcade_request){FGO_ARCADE_PROCESS,3,NULL,4}; CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_INVALID);
    request=(fgo_arcade_request){FGO_ARCADE_PROCESS,3,pid,FGO_ARCADE_INFO_BYTES+1}; CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_INVALID);
    fgo_arcade_service_stats stats={0}; CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK);
    CHECK(stats.requests_served==2&&stats.requests_unserved==1&&stats.requests_protected_refused==32&&stats.game_process_registered==1&&stats.game_process_id==0x9ce4&&stats.game_exit_announced==1);

    /* Guest binding: blocks of the verified layout. */
    uint8_t *req=calloc(1,FGO_ARCADE_REQUEST_BLOCK_BYTES),*state=calloc(1,FGO_ARCADE_STATE_BLOCK_BYTES),*before=malloc(FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(req&&state&&before);
    fgo_arcade_binding *binding=NULL;
    CHECK(fgo_arcade_binding_create(NULL,note,NULL,&binding)==FGO_INVALID&&fgo_arcade_binding_create(service,note,NULL,NULL)==FGO_INVALID);
    CHECK(fgo_arcade_binding_create(service,note,NULL,&binding)==FGO_OK);
    CHECK(fgo_arcade_binding_exchange(binding,NULL,state)==FGO_INVALID&&fgo_arcade_binding_exchange(binding,req,NULL)==FGO_INVALID);
    /* Empty request block: lifecycle and configuration appear, nothing else. */
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&!notes);
    CHECK(state[0x4e58]==1&&rd64(state+0x4e60)==0x1234&&rd32(state+0xa44c)==1);
    CHECK(state[0xa470+0x7c]=='S'&&state[0xa470+0x7e]=='D'&&state[0xa470+0x80]=='E'&&state[0xa470+0x82]=='J'&&!state[0xa470+0x84]&&!state[0xa470+0x7d]);
    CHECK(rd32(state+0xa470+0x88)==1920&&rd32(state+0xa470+0x8c)==1080&&!rd32(state+0xa470+0x90));
    /* Identity and authentication areas stay zero: board id, region, key id, model, develop, and the whole auth section. */
    for(uint32_t i=0;i<0x7c;i++) CHECK(!state[0xa470+i]);
    CHECK(!state[0xa470+0x86]);
    for(uint32_t i=0x6110;i<0x6ad0;i++) CHECK(!state[i]);
    /* A process request is acknowledged by task number, with the result byte. */
    wr32(req+0x1818,1); wr32(req+0x181c,FGO_ARCADE_PROCESS_TASK_REGISTER_GAME); req[0x1820]=0x44; req[0x1821]=0x33;
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&notes==1&&strstr(last_note,"request served"));
    CHECK(rd32(state+0x4e50)==1&&state[0x4e54]==1);
    CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&stats.game_process_id==0x3344&&stats.requests_served==3);
    /* The same task number is not served twice. */
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&notes==1);
    /* An unknown process task stays unacknowledged, reported once. */
    wr32(req+0x1818,2); wr32(req+0x181c,77);
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&notes==2&&strstr(last_note,"unserved")&&rd32(state+0x4e50)==1);
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&notes==2);
    /* Protected sections: any request leaves the state block untouched. */
    memcpy(before,state,FGO_ARCADE_STATE_BLOCK_BYTES);
    const uint32_t protected_sections[]={0xbf0,0xd00,0xc84,0xcc0};
    for(unsigned i=0;i<4;i++) { wr32(req+protected_sections[i],1); wr32(req+protected_sections[i]+4,1); }
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&notes==6&&strstr(last_note,"protected"));
    CHECK(!memcmp(before,state,FGO_ARCADE_STATE_BLOCK_BYTES));
    /* An unverified ordinary section (credit) is reported and not acknowledged either. */
    wr32(req+0xc40,1); wr32(req+0xc44,2);
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&notes==7&&strstr(last_note,"credit")&&!memcmp(before,state,FGO_ARCADE_STATE_BLOCK_BYTES));
    fgo_arcade_binding_stats bs={0}; CHECK(fgo_arcade_binding_stats_get(binding,&bs)==FGO_OK);
    CHECK(bs.exchanges==7&&bs.requests_served==1&&bs.requests_unserved==2&&bs.requests_protected==4&&bs.unverified_changes==5);
    CHECK(bs.first_unserved_set&&bs.first_unserved_subsystem==FGO_ARCADE_PROCESS&&bs.first_unserved_task==77);
    CHECK(fgo_arcade_binding_stats_get(NULL,&bs)==FGO_INVALID&&fgo_arcade_binding_destroy(NULL)==FGO_INVALID);
    CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK);
    CHECK(fgo_arcade_service_destroy(service)==FGO_OK&&fgo_arcade_service_destroy(NULL)==FGO_INVALID);

    /* Backup: records declared through the block, bytes through the storage abstraction, durable across services. */
    memset(req,0,FGO_ARCADE_REQUEST_BLOCK_BYTES); memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES); memset(&store,0,sizeof store);
    desc.storage=(fgo_arcade_storage){&store,host_read,host_write};
    for(int pass=0;pass<2;pass++) {
        CHECK(fgo_arcade_local_create(&desc,&service)==FGO_OK&&fgo_arcade_binding_create(service,note,NULL,&binding)==FGO_OK);
        uint32_t count=9,sizes[FGO_ARCADE_BACKUP_RECORDS]; uint8_t record[32];
        CHECK(fgo_arcade_service_backup_layout(service,&count,sizes)==FGO_UNAVAILABLE&&!count);
        CHECK(fgo_arcade_service_backup_read(service,0,record,32)==FGO_INVALID);
        memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&!state[0x268+0x19a]);
        /* set-up: owner "SDEJ", two records of 32 and 16 bytes */
        wr32(req+0,(uint32_t)pass+1); wr32(req+4,FGO_ARCADE_BACKUP_TASK_SETUP);
        const uint8_t owner[10]={'S',0,'D',0,'E',0,'J',0,0,0}; memcpy(req+8,owner,10);
        wr32(req+20,2); wr32(req+24,2); wr32(req+28,32); wr32(req+32,2); wr32(req+36,16);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&rd32(state+0x268)==(uint32_t)pass+1&&state[0x268+4]==1);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&state[0x268+0x19a]==1);
        CHECK(fgo_arcade_service_backup_layout(service,&count,sizes)==FGO_OK&&count==2&&sizes[0]==32&&sizes[1]==16);
        CHECK(fgo_arcade_service_backup_read(service,2,record,32)==FGO_INVALID&&fgo_arcade_service_backup_read(service,0,record,16)==FGO_INVALID);
        if(!pass) {
            memset(record,0x77,sizeof record);
            CHECK(fgo_arcade_service_backup_read(service,0,record,32)==FGO_UNAVAILABLE&&record[0]==0x77);
            for(int i=0;i<32;i++) record[i]=(uint8_t)(i*3+1);
            CHECK(fgo_arcade_service_backup_write(service,0,record,32)==FGO_OK&&fgo_arcade_service_backup_write(service,0,record,16)==FGO_INVALID);
            CHECK(store.writes==1&&!strcmp(store.key[0],"backup.sdej.00"));
        } else {
            /* a new service over the same storage restores the record; the unwritten one stays absent */
            memset(record,0,sizeof record);
            CHECK(fgo_arcade_service_backup_read(service,0,record,32)==FGO_OK&&record[0]==1&&record[31]==94);
            CHECK(fgo_arcade_service_backup_read(service,1,record,16)==FGO_UNAVAILABLE);
            CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&stats.backup_records==2&&stats.backup_records_restored==1);
        }
        /* a malformed set-up (zero records) is answered as failed, not as success */
        wr32(req+0,(uint32_t)pass+10); wr32(req+20,0);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&rd32(state+0x268)==(uint32_t)pass+10&&state[0x268+4]==0);
        CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK&&fgo_arcade_service_destroy(service)==FGO_OK);
        memset(req,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);
    }
    /* Default memory storage path: a backend without host storage is created and destroyed. */
    desc.storage=(fgo_arcade_storage){0};
    CHECK(fgo_arcade_local_create(&desc,&service)==FGO_OK);
    /* Ordinary error publication is recorded, not converted to network success.
       The exact guest request/response envelope must progress once per task. */
    uint8_t error_info[4]={0x34,0x12,0x41,0x01};reply.succeeded=7;
    request=(fgo_arcade_request){FGO_ARCADE_ERROR,FGO_ARCADE_ERROR_TASK_SET,error_info,3};
    CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_INVALID&&reply.succeeded==7);
    request.info_bytes=4;error_info[0]=error_info[1]=0;
    CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_INVALID&&reply.succeeded==7);
    error_info[0]=0x34;error_info[1]=0x12;error_info[2]=0xe8;error_info[3]=0x03;
    CHECK(fgo_arcade_service_request(service,&request,&reply)==FGO_INVALID&&reply.succeeded==7);
    error_info[2]=0x41;error_info[3]=0x01;
    CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&!stats.errors_recorded);
    memset(req,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(fgo_arcade_binding_create(service,note,NULL,&binding)==FGO_OK);
    wr32(req+0x1848,10);wr32(req+0x184c,FGO_ARCADE_ERROR_TASK_SET);memcpy(req+0x1850,error_info,4);
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&rd32(state+0x6ad0)==10&&state[0x6ad4]==1);
    CHECK(rd32(state+0x6ad8)==0x01411234); /* original occurrence is number!=0 */
    CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&stats.errors_recorded==1&&stats.last_error_number==0x1234&&stats.last_error_sub_number==321);
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK);
    CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&stats.errors_recorded==1);
    CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&!machine.network.lan_available&&!machine.network.wan_available&&!machine.network_authentication_available&&!machine.machine_identity_available);
    /* Only proven number/subNumber; no invented message/time/history or auth. */
    for(unsigned i=12;i<0x1a8;++i)CHECK(!state[0x6ad0+i]);
    wr32(req+0x1848,11);wr32(req+0x184c,99);
    CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&rd32(state+0x6ad0)==10);
    CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&stats.errors_recorded==1);
    CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK&&fgo_arcade_service_destroy(service)==FGO_OK);
    /* Network address publication. An offline backend publishes "no address"; a backend set
       up with a LAN interface publishes exactly that interface in the network section's plain
       fields (0x4e68: property +0xc, lanAvailable +0x458) and nothing about a WAN, an
       authentication or an identity. The role and the address are independent. */
    {
        enum { NET=0x4e68 };
        static const uint8_t address[4]={192,168,92,11},mask[4]={255,255,255,0},zero[0x460];
        CHECK(fgo_arcade_local_create(&desc,&service)==FGO_OK&&fgo_arcade_binding_create(service,note,NULL,&binding)==FGO_OK);
        memset(req,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0xee,FGO_ARCADE_STATE_BLOCK_BYTES);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&!state[NET+0xc]&&!state[NET+0xd]&&!memcmp(state+NET+0x10,zero,20)&&!state[NET+0x458]);
        /* Only those fields were touched: the rest of the section is not this binding's to write. */
        CHECK(state[NET]==0xee&&state[NET+4]==0xee&&state[NET+0xe]==0xee&&state[NET+0x24]==0xee&&state[NET+0x28]==0xee&&state[NET+0x240]==0xee&&
              state[NET+0x457]==0xee&&state[NET+0x459]==0xee&&state[NET+0x45a]==0xee);
        CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK&&fgo_arcade_service_destroy(service)==FGO_OK);
        fgo_arcade_local_desc net=desc;
        net.network=(fgo_network_state_desc){FGO_NETWORK_STATE_VERSION,FGO_NETWORK_VIRTUAL_CONFIGURED,NULL,{192,168,92,11},24};
        CHECK(fgo_arcade_local_create(&net,&service)==FGO_OK&&fgo_arcade_binding_create(service,note,NULL,&binding)==FGO_OK);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.network.lan_available&&!machine.network.wan_available&&
              !machine.network_authentication_available&&!machine.machine_identity_available&&!machine.lan_install.configured);
        memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&state[NET+0xc]==1&&!state[NET+0xd]&&!memcmp(state+NET+0x10,address,4)&&
              !memcmp(state+NET+0x14,mask,4)&&!memcmp(state+NET+0x18,zero,12)&&state[NET+0x458]==1);
        /* No WAN, no location LAN, no availability or response of the controller, no role. */
        CHECK(!state[NET+0x459]&&!state[NET+0x45a]&&!state[NET]&&!memcmp(state+NET+4,zero,8)&&!memcmp(state+NET+0x24,zero,0x458-0x24)&&
              !state[0x6108]&&!state[0x6109]&&!rd32(state+0x610c));
        /* The identity fields of the system section stay empty with a LAN as without. */
        CHECK(!memcmp(state+0xa470,zero,0x7c));
        CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK&&fgo_arcade_service_destroy(service)==FGO_OK);
        /* A set-up the network rules refuse is refused by the service too. */
        net.network.lan_address[0]=8;CHECK(fgo_arcade_local_create(&net,&service)==FGO_INVALID);
        net.network=(fgo_network_state_desc){FGO_NETWORK_STATE_VERSION,FGO_NETWORK_OFFLINE,NULL,{192,168,92,11},24};CHECK(fgo_arcade_local_create(&net,&service)==FGO_INVALID);
    }
    /* LAN installation role. The role comes only from the start parameters the game wrote
       for its service; nothing else sets it. A server counts itself; a client of a backend
       without a LAN stays pending for the search time and then reports no server. */
    {
        static uint64_t now; now=5000000000u;
        fgo_arcade_local_desc lan=desc; lan.monotonic_ns=test_clock; lan.clock_user=&now;
        CHECK(fgo_arcade_local_create(&lan,&service)==FGO_OK&&fgo_arcade_binding_create(service,note,NULL,&binding)==FGO_OK);
        memset(req,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&!machine.lan_install.configured&&machine.lan_install.role==FGO_ARCADE_LAN_NONE&&machine.lan_install.server_count==FGO_ARCADE_LAN_COUNT_PENDING);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&!state[0x6108]&&!state[0x6109]&&!state[0x610a]&&!rd32(state+0x610c));
        static const char server[]="{\"lan_install\":{\"enable\":true,\"server\":true},\"net_delivery\":{\"enable\":true},\"credit\":{\"config\":{\"freeplay\":false}},\"usb_io\":{\"enable\":true},\"list\":[1,{\"enable\":false},\"}\"]}";
        static const char client[]=" { \"x\" : \"lan_install\" , \"lan_install\" : { \"server\" : false , \"enable\" : true } }\r\n";
        static const char off[]="{\"lan_install\":{\"enable\":false,\"server\":true}}";
        static const char absent[]="{\"net_delivery\":{\"enable\":true}}";
        static const char *const bad[]={"","{","{\"lan_install\":{\"server\":true}}","{\"lan_install\":{\"enable\":1}}","{\"lan_install\":{\"enable\":true,\"enable\":true}}",
            "{\"lan_install\":{\"enable\":true}} x","{\"lan_install\":{\"enable\":true},\"lan_install\":{\"enable\":false}}","[{\"lan_install\":{\"enable\":true}}]","{\"lan_install\":{\"enable\":truex}}","{\"a\":}"};
        CHECK(fgo_arcade_service_start_parameters(NULL,server,sizeof server-1)==FGO_INVALID&&fgo_arcade_service_start_parameters(service,NULL,4)==FGO_INVALID);
        CHECK(fgo_arcade_service_start_parameters(service,server,0)==FGO_INVALID&&fgo_arcade_service_start_parameters(service,server,FGO_ARCADE_START_PARAMETER_BYTES+1)==FGO_INVALID);
        for(unsigned i=1;i<sizeof bad/sizeof bad[0];i++) CHECK(fgo_arcade_service_start_parameters(service,bad[i],strlen(bad[i]))==FGO_INVALID);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&!machine.lan_install.configured);
        CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&!stats.start_parameters_accepted&&stats.start_parameters_rejected==sizeof bad/sizeof bad[0]-1);
        CHECK(fgo_arcade_service_start_parameters(service,client,sizeof client-1)==FGO_OK);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.configured&&machine.lan_install.role==FGO_ARCADE_LAN_CLIENT&&!machine.lan_install.exit_needed&&machine.lan_install.server_count==FGO_ARCADE_LAN_COUNT_PENDING);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&state[0x6108]==1&&!state[0x6109]&&!state[0x610a]&&rd32(state+0x610c)==0xffffffffu);
        now+=(uint64_t)FGO_ARCADE_LAN_SEARCH_SECONDS*1000000000u;
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.server_count==FGO_ARCADE_LAN_COUNT_PENDING);
        now+=1;
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.server_count==0);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&state[0x6108]==1&&!rd32(state+0x610c));
        CHECK(fgo_arcade_service_start_parameters(service,server,sizeof server-1)==FGO_OK);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.role==FGO_ARCADE_LAN_SERVER&&machine.lan_install.server_count==1);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&!state[0x6108]&&state[0x6109]==1&&!state[0x610a]&&rd32(state+0x610c)==1);
        CHECK(fgo_arcade_service_start_parameters(service,off,sizeof off-1)==FGO_OK);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.configured&&machine.lan_install.role==FGO_ARCADE_LAN_NONE&&machine.lan_install.server_count==FGO_ARCADE_LAN_COUNT_PENDING);
        CHECK(fgo_arcade_binding_exchange(binding,req,state)==FGO_OK&&!state[0x6108]&&!state[0x6109]&&rd32(state+0x610c)==0xffffffffu);
        CHECK(fgo_arcade_service_start_parameters(service,absent,sizeof absent-1)==FGO_OK);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.role==FGO_ARCADE_LAN_NONE);
        /* The role is no network result: nothing else in the snapshot moved. */
        CHECK(!machine.network.lan_available&&!machine.network.wan_available&&!machine.network_authentication_available&&!machine.machine_identity_available);
        CHECK(fgo_arcade_service_stats_get(service,&stats)==FGO_OK&&stats.start_parameters_accepted==4);
        CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK&&fgo_arcade_service_destroy(service)==FGO_OK);
        /* Without a clock the search never runs out: a client stays pending. */
        CHECK(fgo_arcade_local_create(&desc,&service)==FGO_OK&&fgo_arcade_service_start_parameters(service,client,sizeof client-1)==FGO_OK);
        CHECK(fgo_arcade_service_machine(service,&machine)==FGO_OK&&machine.lan_install.role==FGO_ARCADE_LAN_CLIENT&&machine.lan_install.server_count==FGO_ARCADE_LAN_COUNT_PENDING);
        CHECK(fgo_arcade_service_destroy(service)==FGO_OK);
        /* A backend table without the entry takes no start parameters. */
        fgo_arcade_service_api bare={FGO_ARCADE_SERVICE_VERSION,NULL,bare_machine,bare_request,bare_stats,bare_layout,bare_record_read,bare_record_write,NULL,NULL};
        CHECK(fgo_arcade_service_create(&bare,&service)==FGO_OK&&fgo_arcade_service_start_parameters(service,server,sizeof server-1)==FGO_UNAVAILABLE&&fgo_arcade_service_destroy(service)==FGO_OK);
    }
    /* The game's pre-boot settings file. The two checksums of the main-unit file are the ones
       of the file a reference installation saved from the game's own settings menu. */
    {
        uint8_t file[FGO_ARCADE_PREDATA_FILE_BYTES],other[FGO_ARCADE_PREDATA_FILE_BYTES]; fgo_arcade_predata settings={FGO_ARCADE_STARTUP_MAIN_UNIT},back={7};
        CHECK(fgo_arcade_predata_encode(NULL,file)==FGO_INVALID&&fgo_arcade_predata_encode(&settings,NULL)==FGO_INVALID);
        settings.startup_mode=2; CHECK(fgo_arcade_predata_encode(&settings,file)==FGO_INVALID); settings.startup_mode=FGO_ARCADE_STARTUP_MAIN_UNIT;
        CHECK(fgo_arcade_predata_encode(&settings,file)==FGO_OK);
        CHECK(rd32(file)==0x80&&file[4]==0x78&&file[5]==0x8e&&file[14]==0x1b&&file[15]==0xa7&&rd32(file+0x10)==0x17111116&&rd32(file+0x14)==0x80);
        for(unsigned i=6;i<14;i++) CHECK(!file[i]);
        for(unsigned i=0x18;i<FGO_ARCADE_PREDATA_FILE_BYTES;i++) CHECK(file[i]==(i==0x53||i==0x55||i==0x56||i==0x57));
        CHECK(fgo_arcade_predata_decode(file,sizeof file,&back)==FGO_OK&&back.startup_mode==FGO_ARCADE_STARTUP_MAIN_UNIT);
        settings.startup_mode=FGO_ARCADE_STARTUP_SATELLITE;
        CHECK(fgo_arcade_predata_encode(&settings,other)==FGO_OK&&!other[0x53]&&other[0x55]==1&&memcmp(file,other,sizeof file));
        CHECK(fgo_arcade_predata_decode(other,sizeof other,&back)==FGO_OK&&back.startup_mode==FGO_ARCADE_STARTUP_SATELLITE);
        CHECK(fgo_arcade_predata_decode(file,sizeof file-1,&back)==FGO_INVALID&&fgo_arcade_predata_decode(NULL,sizeof file,&back)==FGO_INVALID);
        other[0x53]=1; CHECK(fgo_arcade_predata_decode(other,sizeof other,&back)==FGO_INVALID);   /* data changed, checksum not */
        memcpy(other,file,sizeof file); other[7]=1; CHECK(fgo_arcade_predata_decode(other,sizeof other,&back)==FGO_INVALID);
        memcpy(other,file,sizeof file); other[0]=0x81; CHECK(fgo_arcade_predata_decode(other,sizeof other,&back)==FGO_INVALID);
    }
    free(req); free(state); free(before);
    puts("FIXTURE arcade service: typed interface, local backend, protected refusal and guest block binding checks passed");
    return 0;
}
