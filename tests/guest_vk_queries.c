/* Owned logical-name oracle; no Vulkan query result, native game or GPU use. */
#include "guest_vk_queries.h"
#include <stdio.h>
#include <string.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do {if(!(x)){fprintf(stderr,"queries line%d: %s\n",__LINE__,#x);return 1;}++checks;}while(0)
static int owner(void *p){return *(int*)p;}
int main(void){
 unsigned checks=0;int current_owner=1;fgo_vk_guest_environment env={0};env.version=1;env.user=&current_owner;env.owner_thread=owner;
 fgo_vk_guest_queries *q=NULL;CHECK(fgo_vk_guest_queries_open(&env,&q)==FGO_OK&&q);
 uint32_t names[32]={0};uint64_t result=UINT64_C(0xfedcba9876543210);uint32_t handled=0;
 fgo_stream_args a={{UINT64_C(0x8000000000000020),PTR(names)},{0}};
 CHECK(fgo_vk_guest_queries_call(q,"glGenQueries",&a,&result,&handled)==FGO_OK&&handled&&result==UINT64_C(0xfedcba9876543210));
 for(unsigned i=0;i<32;++i){CHECK(names[i]==i+1);a=(fgo_stream_args){{names[i]},{0}};CHECK(fgo_vk_guest_queries_call(q,"glIsQuery",&a,&result,&handled)==FGO_OK&&handled&&!result);}
 uint32_t remove[]={0,names[0],names[0],UINT32_MAX,names[31]};a=(fgo_stream_args){{5,PTR(remove)},{0}};
 CHECK(fgo_vk_guest_queries_call(q,"glDeleteQueries",&a,&result,&handled)==FGO_OK);
 fgo_vk_guest_query_stats before={0};CHECK(fgo_vk_guest_queries_stats(q,&before)==FGO_OK&&before.names_generated==32&&before.names_deleted==2&&before.names_live==30);
 uint32_t next[3]={0};a=(fgo_stream_args){{3,PTR(next)},{0}};CHECK(fgo_vk_guest_queries_call(q,"glGenQueries",&a,&result,&handled)==FGO_OK);
 CHECK(next[0]==33&&next[1]==34&&next[2]==35);
 uint64_t untouched=UINT64_C(0xabcdef0123456789);a=(fgo_stream_args){{names[1],0x8867,PTR(&untouched)},{0}};
 result=UINT64_C(0x76543210fedcba98);
 const char *unsupported[]={"glQueryCounter","glBeginQuery","glEndQuery","glCreateQueries","glGetQueryObjectiv","glGetQueryObjectui64v","glGetQueryiv"};
 for(unsigned i=0;i<sizeof unsupported/sizeof *unsupported;++i){CHECK(fgo_vk_guest_queries_call(q,unsupported[i],&a,&result,&handled)==FGO_UNAVAILABLE&&handled&&result==UINT64_C(0x76543210fedcba98)&&untouched==UINT64_C(0xabcdef0123456789));}
 CHECK(fgo_vk_guest_queries_call(q,"owned_unknown",&a,&result,&handled)==FGO_UNAVAILABLE&&!handled);
 a=(fgo_stream_args){{0,0},{0}};CHECK(fgo_vk_guest_queries_call(q,"glGenQueries",&a,&result,&handled)==FGO_OK);
 CHECK(fgo_vk_guest_queries_call(q,"glDeleteQueries",&a,&result,&handled)==FGO_OK);
 a=(fgo_stream_args){{UINT32_MAX,PTR(next)},{0}};CHECK(fgo_vk_guest_queries_call(q,"glGenQueries",&a,&result,&handled)!=FGO_OK);
 current_owner=0;CHECK(fgo_vk_guest_queries_close(q)==FGO_INVALID);CHECK(fgo_vk_guest_queries_call(q,"glIsQuery",&a,&result,&handled)==FGO_INVALID);current_owner=1;
 fgo_vk_guest_query_stats after={0};CHECK(fgo_vk_guest_queries_close_report(q,&after)==FGO_OK);
 CHECK(after.names_generated==35&&after.names_deleted==2&&after.names_released==35&&!after.names_live&&after.unavailable==7);
 printf("PASS: %u checks; owned query-name reservation/deletion only; unsupported native execution/results unchanged\n",checks);return 0;
}
