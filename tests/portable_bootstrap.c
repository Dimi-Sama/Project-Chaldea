#include "portable_bootstrap.h"
#include <stdio.h>
#include <string.h>
#define BASE UINT64_C(0x140000000)
static unsigned checks;
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"portable check%u line%d: %s\n",checks,__LINE__,#x);return 1;}}while(0)
typedef struct {uint8_t ctl[0x60],task[0x114],enabled;uint32_t present,fail_rva,ncalls,rvas[24],bad_arguments;uint64_t args[24];} mock;
static void put32(uint8_t *p,uint32_t v){for(unsigned i=0;i<4;++i)p[i]=(uint8_t)(v>>(8*i));}
static void put64(void *p,uint64_t v){uint8_t *b=p;for(unsigned i=0;i<8;++i)b[i]=(uint8_t)(v>>(8*i));}
static fgo_status read_guest(void *user,uint64_t at,void *out,uint32_t n){
    mock *m=user;uint64_t c=BASE+0x1c159f0;
    if(at>=c&&at+n<=c+sizeof m->ctl){memcpy(out,m->ctl+at-c,n);return FGO_OK;}
    if(at==BASE+0x1c7bd08&&n==8){put64(out,m->present?BASE+0x2000000:0);return FGO_OK;}
    if(at==BASE+0x2000110&&n==4){memcpy(out,m->task+0x110,4);return FGO_OK;}
    if(at==BASE+0x1f1c611&&n==1){*(uint8_t*)out=m->enabled;return FGO_OK;}
    if(at==BASE+0x3000000&&n==8){put64(out,BASE+0x3001000);return FGO_OK;}
    if(at==BASE+0x3001008&&n==8){put64(out,BASE+0xde1320);return FGO_OK;}
    return FGO_INVALID;
}
static fgo_status invoke(void *user,uint64_t target,const uint64_t *a,uint32_t n,uint64_t *out){
    mock *m=user;uint32_t rva=(uint32_t)(target-BASE);unsigned i=m->ncalls++;
    if(i>=24)return FGO_INVALID;m->rvas[i]=rva;m->args[i]=n?a[0]:0;*out=0;
    if(rva==m->fail_rva)return FGO_UNAVAILABLE;
    if(rva==0xdd57f0&&!(n==2&&a[0]==0&&a[1]==1))m->bad_arguments=1;
    if(rva==0x271d50)*out=BASE+0x1c148e0;
    if(rva==0x271e00&&!(n==1&&a[0]==BASE+0x1c148e0))m->bad_arguments=1;
    if(rva==0xde1080)*out=BASE+0x3000000;
    if(rva==0xde1320&&!(n==1&&a[0]==BASE+0x3000000))m->bad_arguments=1;
    if(rva==0x27ecd0&&!(n==1&&a[0]==1))m->bad_arguments=1;
    if(rva==0x27ea60||rva==0xaac530||rva==0xaac3d0)m->bad_arguments=1;
    return FGO_OK;
}
static void ready(mock *m){memset(m,0,sizeof *m);m->present=1;put32(m->ctl+0x54,2);put32(m->task+0x110,12);}
int main(void){
    mock m;ready(&m);fgo_portable_guest g={{BASE,&m,read_guest},invoke,0};fgo_portable_tail t={0};fgo_portable_options o={0};uint32_t due=0;
    CHECK(fgo_portable_tail_due(&g,&t,&due)==FGO_OK&&due);
    /* Task state alone is insufficient: the original predicate must have put
       the sub in exit phase, without another request/exit already in progress. */
    const unsigned offsets[]={0,0x38,0x54,0x58,0x20,0x18,0x48};
    for(unsigned k=0;k<7;++k){ready(&m);unsigned off=offsets[k];put32(m.ctl+off,1);
        CHECK(fgo_portable_tail_due(&g,&t,&due)==FGO_OK&&!due);}
    ready(&m);put32(m.task+0x110,11);CHECK(fgo_portable_tail_due(&g,&t,&due)==FGO_OK&&!due);
    ready(&m);m.present=0;CHECK(fgo_portable_tail_due(&g,&t,&due)==FGO_OK&&!due);
    for(unsigned closing=0;closing<=1;++closing){ready(&m);memset(&t,0,sizeof t);o.start_closing_task=closing;uint8_t before[0x60];memcpy(before,m.ctl,sizeof before);
        CHECK(fgo_portable_run_tail(&g,&o,&t)==FGO_OK&&t.completed&&t.executions==1&&!t.failed);
        CHECK(!memcmp(before,m.ctl,sizeof before)&&!m.bad_arguments);
        CHECK(t.steps_done==9+closing&&t.order_count==9+closing&&m.ncalls==11+closing);
        CHECK(t.calls[3]==closing);for(unsigned i=0;i<10;++i)if(i!=3)CHECK(t.calls[i]==1);
        unsigned last=0;for(unsigned i=0;i<t.order_count;++i){CHECK(t.order[i]>last);last=t.order[i];}CHECK(last==10);
        CHECK(fgo_portable_tail_due(&g,&t,&due)==FGO_OK&&!due);
        CHECK(fgo_portable_run_tail(&g,&o,&t)==FGO_INVALID&&m.ncalls==11+closing);}
    ready(&m);memset(&t,0,sizeof t);o.start_closing_task=0;m.fail_rva=0xdd12f0;
    CHECK(fgo_portable_run_tail(&g,&o,&t)==FGO_UNAVAILABLE&&t.failed&&!t.completed&&t.step==5);
    CHECK(fgo_portable_run_tail(&g,&o,&t)==FGO_INVALID&&t.executions==1);
    ready(&m);memset(&t,0,sizeof t);m.enabled=1;
    CHECK(fgo_portable_run_tail(&g,&o,&t)==FGO_UNAVAILABLE&&t.failed&&t.step==8); /* no enable-byte synthesis */
    o.title_service_enabled=1;CHECK(fgo_portable_options_validate(&o)==FGO_INVALID);
    printf("PASS: %u portable trigger/order/ABI arguments/one-shot/readonly/failure contract checks\n",checks);return 0;
}
