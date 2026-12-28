/* guest_snapshot.h in C++: the reference of tests/snapshot_compare.cpp, and the program's own without cargo. */
#include "guest_snapshot.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
struct fgo_snapshots{
    fgo_snapshots_host host;std::string directory;std::vector<std::pair<uint64_t,uint64_t>> sections;
    fgo_indexed_snapshot last;uint64_t probes[2]={};
    uint8_t verdict[FGO_SNAPSHOT_SECTIONS]={};uint32_t verdict_uses=0;              /* 0 unknown, 1 read-only, 2 not */
    struct Region{uint64_t base,bytes,allocation;uint32_t protect,page;} regions[8];uint32_t region_count=0,region_uses=0;uint64_t stack=0;
    struct{uint64_t accepted,rejected,bucket[4],nonZeroOffset,countNotQuads,otherTable,otherReturn;int32_t maxDrawcount;
        uint32_t reason,array,entry,ret;int32_t drawcount;uint64_t arrays[3],sp;} t={};
    bool range_known=false;uint64_t range_bytes=0;
};
static bool snapshot_span_read_only(const fgo_snapshots &p,uint64_t at,uint64_t bytes){
    /* pages larger than 4 KiB: a section's edge shares a page with its neighbour, whose protection it then has */
    if(const uint64_t page=p.host.page;page>4096){const uint64_t begin=(at+page-1)&~(page-1),end=(at+bytes)&~(page-1);if(end<=begin)return false;at=begin;bytes=end-begin;}
    for(const uint64_t end=at+bytes;at<end;){uint64_t next=0;uint32_t read_only=0;if(!p.host.region(at,&next,&read_only)||!read_only||next<=at)return false;at=next;}
    return true;
}
/* The image's protections are set once, before any guest code runs. A verdict is kept and asked for again every 65536th time. */
static bool snapshot_section_read_only(fgo_snapshots &p,uint32_t index){
    const auto &x=p.sections[index];
    if(p.verdict[index]&&(++p.verdict_uses&65535))return p.verdict[index]==1;
    const bool read_only=snapshot_span_read_only(p,x.first,x.second);p.verdict[index]=read_only?1:2;return read_only;
}
/* Memory whose mapping cannot change while the thread runs: its own stack, a read-only section, or a read-only region inside
   one section rounded to pages (the system reports .rdata that way: it ends on a page). */
static bool snapshot_region_static(fgo_snapshots &p,uint64_t base,uint64_t bytes,uint32_t protect){
    if(!bytes||base>UINT64_MAX-bytes)return false;
    if(p.stack&&base>=p.stack&&base-p.stack<=p.host.stack_bytes&&bytes<=p.host.stack_bytes-(base-p.stack))return true;
    for(uint32_t i=0;i<p.sections.size();++i){const uint64_t start=p.sections[i].first,span=p.sections[i].second;
        if(base>=start&&base-start<=span&&bytes<=span-(base-start)&&snapshot_section_read_only(p,i))return true;
        const uint64_t pages=(span+4095)&~(uint64_t)4095;const uint32_t access=protect&0xff;
        if(base>=start&&base-start<=pages&&bytes<=pages-(base-start))return access==2||access==0x20;} /* PAGE_READONLY, PAGE_EXECUTE_READ */
    return false;
}
/* The general probe walks up to 64 regions, one question to the system each: thousands per battle frame. For a span inside a
   region known to stay, the first answer is used again; contiguous_bytes is then the run to that region's end, marked as cut.
   Every 4096th time all is forgotten and asked again. */
static fgo_status snapshot_probe(void *user,uint64_t address,uint32_t bytes,fgo_indexed_diagnostic_span *out){
    fgo_snapshots &p=*(fgo_snapshots*)user;
    if(++p.region_uses&4095){
        for(uint32_t i=0;i<p.region_count;++i){const auto &r=p.regions[i];
            if(address>=r.base&&address-r.base<r.bytes&&bytes<=r.bytes-(address-r.base)){
                *out={};out->address=address;out->contiguous_bytes=r.bytes-(address-r.base);out->region_base=r.base;out->region_bytes=r.bytes;
                out->allocation_base=r.allocation;out->mapped=1;out->readable=1;out->page_size=r.page;out->protect=r.protect;out->contiguous_truncated=1;return FGO_OK;}}
    }else p.region_count=0;
    const bool in_stack=p.stack&&address>=p.stack&&address-p.stack<p.host.stack_bytes;
    if(p.host.own_stack&&in_stack&&bytes<=p.host.stack_bytes-(address-p.stack)){
        *out={};out->address=address;out->contiguous_bytes=p.stack+p.host.stack_bytes-address;out->region_base=p.stack;out->region_bytes=p.host.stack_bytes;
        out->allocation_base=p.stack;out->mapped=1;out->readable=1;out->page_size=4096;out->protect=4;out->contiguous_truncated=1;return FGO_OK;}
    bool known=in_stack;for(const auto &x:p.sections)known|=address>=x.first&&address-x.first<x.second;
    ++p.probes[known?0:1];
    const fgo_status status=p.host.memory.probe(p.host.memory.user,address,bytes,out);
    if(status==FGO_OK&&out->mapped==1&&out->readable==1&&p.region_count<8&&snapshot_region_static(p,out->region_base,out->region_bytes,out->protect))
        p.regions[p.region_count++]={out->region_base,out->region_bytes,out->allocation_base,out->protect,out->page_size};
    return status;
}
static fgo_status snapshot_read(void *user,uint64_t address,uint8_t *out,uint32_t bytes){const auto &m=((fgo_snapshots*)user)->host.memory;return m.read(m.user,address,out,bytes);}
void fgo_snapshots_report(const fgo_snapshots *it){
    const auto &p=*it;const auto &t=p.t;if(!t.accepted&&!t.rejected)return;typedef unsigned long long U;
    FILE *f=fopen((p.directory+"/indexed-snapshot.json").c_str(),"wb");if(!f)return;
    fprintf(f,"{\"schema\":\"fgoac.indexed-snapshot/1\",\"contractMaxDrawcount\":%d,\"acceptedCalls\":%llu,\"rejectedCalls\":%llu,\"maxDrawcount\":%d,",FGO_INDEXED_SNAPSHOT_MAX,(U)t.accepted,(U)t.rejected,t.maxDrawcount);
    fprintf(f,"\"drawcountHistogram\":{\"0\":%llu,\"1\":%llu,\"2..64\":%llu,\"65..512\":%llu},",(U)t.bucket[0],(U)t.bucket[1],(U)t.bucket[2],(U)t.bucket[3]);
    fprintf(f,"\"expectedNotEnforced\":{\"callsWithNonZeroOffset\":%llu,\"callsWithCountNotMultipleOf6\":%llu,\"callsWithOtherIndexTable\":%llu,\"callsWithOtherReturnRva\":%llu},",
        (U)t.nonZeroOffset,(U)t.countNotQuads,(U)t.otherTable,(U)t.otherReturn);
    fprintf(f,"\"elementRange\":{\"current\":%s,\"bytes\":%llu},\"rejection\":",p.range_known?"true":"false",(U)p.range_bytes);
    if(!t.rejected)fprintf(f,"null");
    else fprintf(f,"{\"reason\":%u,\"rule\":%u,\"array\":%u,\"entry\":%u,\"drawcount\":%d,\"count\":\"0x%llx\",\"indices\":\"0x%llx\",\"basevertex\":\"0x%llx\",\"calleeRsp\":\"0x%llx\",\"returnRva\":\"0x%x\"}",
        t.reason,t.reason/10,t.array,t.entry,t.drawcount,(U)t.arrays[0],(U)t.arrays[1],(U)t.arrays[2],(U)t.sp,t.ret);
    fprintf(f,"}\n");fclose(f);
}
fgo_snapshots *fgo_snapshots_create(const fgo_snapshots_host *host){
    auto p=new fgo_snapshots;p->host=*host;p->directory=host->directory;
    for(uint32_t i=0;i<host->section_count&&i<FGO_SNAPSHOT_SECTIONS;++i)p->sections.push_back({host->sections[i][0],host->sections[i][1]});
    return p;
}
void fgo_snapshots_destroy(fgo_snapshots *p){delete p;}
void fgo_snapshots_probes(const fgo_snapshots *p,uint64_t out[2]){out[0]=p->probes[0];out[1]=p->probes[1];}
const fgo_indexed_snapshot *fgo_snapshots_take(fgo_snapshots *p,const fgo_snapshot_call *c){
    if(p->stack!=c->stack){p->stack=c->stack;p->region_count=0;}
    p->range_known=c->range_known;p->range_bytes=c->range_known?c->range_bytes:0;
    fgo_indexed_snapshot_section sections[FGO_SNAPSHOT_SECTIONS];const uint32_t count=(uint32_t)p->sections.size();
    for(uint32_t i=0;i<count;++i)sections[i]={p->sections[i].first,p->sections[i].second,snapshot_section_read_only(*p,i)?0u:1u};
    const uint64_t *a=c->arguments;fgo_indexed_snapshot_request request={};request.mode=(uint32_t)a[0];request.type=(uint32_t)a[2];request.drawcount_slot=a[4];
    request.count=a[1];request.indices=a[3];request.basevertex=a[5];request.callee_sp=c->sp;request.stack_base=c->stack;request.stack_bytes=p->host.stack_bytes;
    request.sections=sections;request.section_count=count;request.element_range_known=c->range_known;request.element_range_bytes=c->range_bytes;
    const fgo_indexed_diagnostic_callbacks memory={p,snapshot_probe,snapshot_read};
    fgo_indexed_snapshot_take(&request,&memory,&p->last);
    const fgo_indexed_snapshot &s=p->last;auto &t=p->t;bool changed=false;const int32_t n=s.drawcount;typedef unsigned long long U;char text[320];
    if(s.status){++t.rejected;t.reason=s.reason;t.array=s.array;t.entry=s.entry;t.ret=(uint32_t)c->return_rva;t.drawcount=n;t.arrays[0]=a[1];t.arrays[1]=a[3];t.arrays[2]=a[5];t.sp=c->sp;changed=true;
        snprintf(text,sizeof text,"DEVICE indexed snapshot refused: rule %u (reason %u) array %u entry %u drawcount %d ret=%llx; no native draw",s.reason/10,s.reason,s.array,s.entry,n,(U)c->return_rva);p->host.log(text);
    }else{
        bool offset=false,quads=false;for(int32_t i=0;i<n;++i){offset|=s.indices[i]!=0;quads|=s.count[i]%6!=0;}
        const unsigned bucket=!n?0:n==1?1:n<=64?2:3;
        changed=!t.accepted++;changed|=!t.bucket[bucket]++;if(n>t.maxDrawcount){t.maxDrawcount=n;changed=true;}
        if(offset)changed|=!t.nonZeroOffset++;if(quads)changed|=!t.countNotQuads++;
        if(n&&a[3]!=p->host.image+0x14d86e0)changed|=!t.otherTable++;if(c->return_rva!=0xbff82c)changed|=!t.otherReturn++;
        if(changed){snprintf(text,sizeof text,"DEVICE indexed snapshot accepted: drawcount %d indices %llu ret=%llx (%u probes, %u reads, %llu bytes; largest batch so far %d)",n,(U)s.total_indices,(U)c->return_rva,s.probe_calls,s.read_calls,(U)s.bytes_read,t.maxDrawcount);p->host.log(text);}
    }
    if(changed)fgo_snapshots_report(p);
    return &p->last;
}
