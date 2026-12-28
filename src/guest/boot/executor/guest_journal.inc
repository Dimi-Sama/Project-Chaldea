/* guest_journal.h in C++: the reference of tests/journal_compare.cpp, and the program's own without cargo. */
#include "guest_journal.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
struct fgo_journal {
    fgo_journal_host host;std::string directory;mutable std::mutex guard;
    struct Milestone{uint32_t rva;std::string label;double ms=-1;uint64_t order=0;int32_t thread=0;};
    struct File{std::string op,path,result;uint32_t where;uint64_t from;};
    std::vector<Milestone> milestones;std::vector<uint32_t> first,at_main;std::vector<File> files;std::vector<std::string> processes;
};
typedef unsigned long long JournalU;
static const char *const JOURNAL_WHERE[]={"refused","read-only root","writable root"};
static void journal_log(const fgo_journal *p,const char *format,...){char t[4096];va_list l;va_start(l,format);vsnprintf(t,sizeof t,format,l);va_end(l);p->host.log(t);}
static uint64_t journal_rva(const fgo_journal *p,uint64_t at){return at-p->host.image<p->host.image_bytes?at-p->host.image:at;}
fgo_journal *fgo_journal_create(const fgo_journal_host *host){
    auto p=new fgo_journal;p->host=*host;p->directory=host->directory;
    if(FILE *f=fopen((p->directory+"/milestones.txt").c_str(),"rb")){char line[512];
        while(fgets(line,sizeof line,f)){unsigned rva=0;int used=0;if(line[0]=='#'||sscanf(line,"%x %n",&rva,&used)<1)continue;
            fgo_journal::Milestone m;m.rva=rva;m.label=line+used;while(!m.label.empty()&&(m.label.back()=='\n'||m.label.back()=='\r'))m.label.pop_back();p->milestones.push_back(m);}
        fclose(f);}
    return p;
}
void fgo_journal_destroy(fgo_journal *p){delete p;}
uint32_t fgo_journal_milestone(const fgo_journal *p,uint32_t index,uint32_t *rva){if(index>=p->milestones.size())return 0;*rva=p->milestones[index].rva;return 1;}
void fgo_journal_first(fgo_journal *p,uint32_t rva,int32_t thread){
    std::vector<std::string> labels;uint64_t count;
    {std::lock_guard<std::mutex> lock(p->guard);p->first.push_back(rva);count=p->first.size();
        for(auto &m:p->milestones)if(m.rva==rva&&m.ms<0){m.ms=p->host.now();m.order=count;m.thread=thread;labels.push_back(m.label);}}
    for(auto &label:labels)journal_log(p,"MILESTONE %s (rva %x, thread %d, %llu functions entered so far)",label.c_str(),rva,thread,(JournalU)count);
}
uint64_t fgo_journal_functions(const fgo_journal *p){std::lock_guard<std::mutex> lock(p->guard);return p->first.size();}
void fgo_journal_at_main(fgo_journal *p){std::lock_guard<std::mutex> lock(p->guard);if(p->at_main.empty())for(uint32_t f:p->first)p->at_main.push_back(__atomic_load_n(&p->host.entries[f],__ATOMIC_RELAXED));}
void fgo_journal_file(fgo_journal *p,const char *op,const char *path,uint32_t where,const char *result,uint64_t from){
    if(!path)path="(null)";{std::lock_guard<std::mutex> lock(p->guard);p->files.push_back({op,path,result,where,from});}
    journal_log(p,"FS %s \"%s\" -> %s, %s (from %llx)",op,path,JOURNAL_WHERE[where],result,(JournalU)journal_rva(p,from));
}
void fgo_journal_process(fgo_journal *p,const char *command){std::lock_guard<std::mutex> lock(p->guard);p->processes.push_back(command);}
static void journal_text(FILE *f,const char *s){
    fputc('"',f);
    for(;*s;++s){const unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')fprintf(f,"\\%c",c);else if(c<0x20||c>=0x7f)fprintf(f,"\\u%04x",c);else fputc(c,f);}
    fputc('"',f);
}
static void journal_stack(FILE *f,const fgo_journal_stack &s){fputc('[',f);for(uint32_t i=0;i<s.count;++i)fprintf(f,"%s\"0x%x\"",i?", ":"",s.frames[i]);fputc(']',f);}
static void journal_module(FILE *f,const fgo_journal_end *e,uint64_t at){
    char name[261]={};uint64_t rva=0;const bool in=at&&e->module(at,name,260,&rva);
    fputs("\"module\": ",f);journal_text(f,name);fputs(", \"module_rva\": ",f);if(in)fprintf(f,"\"0x%llx\"",(JournalU)rva);else fputs("null",f);
}
static void journal_trace(FILE *f,const fgo_journal_end *e){
    if(!e->trace_available){fputs(" \"host_cpp_trace\": {\"enabled\": false, \"available\": false, \"capacity\": 0, \"observed\": 0, \"captured\": 0, \"samples\": []},\n",f);return;}
    fprintf(f," \"host_cpp_trace\": {\"enabled\": %s, \"available\": true, \"capacity\": %u, \"observed\": %u, \"captured\": %u, \"module_lookup\": \"at-report\", \"samples\": [",
        e->trace_enabled?"true":"false",e->trace_capacity,e->trace_observed,e->trace_count);
    for(uint32_t i=0;i<e->trace_count;++i){const auto &x=e->trace[i];
        fprintf(f,"%s\n  {\"index\": %u, \"native_thread_id\": %u, \"guest_thread_id\": %d, \"in_guest\": %s, \"exception_address\": \"0x%llx\", ",i?",":"",x.index,x.native_thread,x.thread,x.in_guest?"true":"false",(JournalU)x.address);
        journal_module(f,e,x.address);fprintf(f,", \"number_parameters\": %u, \"exception_information\": [",x.parameters);
        for(uint32_t j=0;j<x.captured;++j)fprintf(f,"%s\"0x%llx\"",j?", ":"",(JournalU)x.information[j]);
        fputs("], \"throw_info\": ",f);if(x.captured>=3){fputc('{',f);journal_module(f,e,x.information[2]);fputc('}',f);}else fputs("null",f);
        fputs(", \"throw_image\": ",f);if(x.captured>=4){fputc('{',f);journal_module(f,e,x.information[3]);fputc('}',f);}else fputs("null",f);
        fputc('}',f);}
    fputs("\n ]},\n",f);
}
static bool journal_run(const fgo_journal *p,const fgo_journal_end *e){
    FILE *f=fopen((p->directory+"/boot_run.json").c_str(),"wb");if(!f)return false;
    const auto rva=[&](uint64_t at){return (JournalU)journal_rva(p,at);};const auto yes=[](uint32_t b){return b?"true":"false";};
    fprintf(f,"{\n \"profile\": \"%s\",\n \"guest_command_line\": [",e->profile);
    for(uint32_t i=0;i<e->argument_count;++i){if(i)fputs(", ",f);journal_text(f,e->arguments[i]);}
    static const char *const part[]={"timing","camera_timing","task_timing","camera_rebuild_probe"};
    fputc(']',f);for(int i=0;i<4;++i)fprintf(f,",\n \"%s\": %s",part[i],e->parts[i]);
    const auto &v=*e->cadence;
    fprintf(f,",\n \"high_fps_cadence\": {\"enabled\":%s,\"targetHz\":%u,\"passes\":%llu,\"controls\":%llu,\"extraRenders\":%llu,\"controlOnlyPasses\":%llu,\"forcedFirstControls\":%llu,\"cameraInterpolations\":%llu}",yes(v.enabled),v.target_hz,
        (JournalU)v.passes_planned,(JournalU)v.controls_run,(JournalU)v.extra_renders_executed,(JournalU)v.control_only_passes,(JournalU)v.forced_first_controls,(JournalU)v.camera_interpolations);
    fprintf(f,",\n \"pose_timing\": %s,\n \"skipped_function\": \"0x%x\",\n \"skipped_function_calls\": %llu,\n \"elapsed_ms\": %.1f,\n \"stop\": {\"kind\": ",e->parts[4],e->skipped,(JournalU)e->skipped_calls,p->host.now());
    journal_text(f,e->kind);fputs(", \"detail\": ",f);journal_text(f,e->detail);fputs(", \"symbol\": ",f);journal_text(f,e->symbol);
    fprintf(f,", \"thread\": %d, \"innermost_function\": \"0x%x\", \"return_address_rva\": \"0x%llx\", \"function_of_return_address\": \"0x%x\", \"site_rva\": \"0x%x\", \"target\": \"0x%llx\", \"rsp\": \"0x%llx\", \"args\": [",
        e->thread,e->innermost,rva(e->returns_to),p->host.function_of(e->returns_to),e->site,rva(e->target),(JournalU)e->sp);
    for(int i=0;i<6;++i)fprintf(f,"%s\"0x%llx\"",i?", ":"",(JournalU)e->stop_arguments[i]);
    const uint64_t *r=e->registers;fprintf(f,"], \"registers\": {\"rax\": \"0x%llx\", \"rcx\": \"0x%llx\", \"rdx\": \"0x%llx\", \"r8\": \"0x%llx\", \"r9\": \"0x%llx\"}, \"stack\": ",(JournalU)r[0],(JournalU)r[1],(JournalU)r[2],(JournalU)r[3],(JournalU)r[4]);
    journal_stack(f,e->stack);fputs("},\n \"milestones\": [",f);int n=0;
    for(auto &m:p->milestones)if(m.ms>=0){fprintf(f,"%s\n  {\"label\": ",n++?",":"");journal_text(f,m.label.c_str());
        fprintf(f,", \"rva\": \"0x%x\", \"ms\": %.3f, \"functions_entered_before\": %llu, \"thread\": %d}",m.rva,m.ms,(JournalU)m.order-1,m.thread);}
    const auto initializers=[&](const char *name,const fgo_journal_initializers &i){fprintf(f,"\"%s\": {\"slots\": %d, \"returned\": %d, \"finished\": %s, \"running_index\": %d, \"running_rva\": \"0x%llx\"}",name,i.slots,i.done,yes(i.finished),i.index,rva(i.current));};
    fputs("\n ],\n \"static_initializers\": {",f);initializers("c",e->c);fputs(", ",f);initializers("cpp",e->cpp);
    fprintf(f,"},\n \"functions_in_table\": %u,\n \"functions_executed\": %llu,\n",e->functions_in_table,(JournalU)p->first.size());
    const struct{const char *name;uint64_t n;} counts[]={{"function_entries",e->entries},{"direct_calls",e->direct},{"indirect_calls",e->indirect},{"virtual_calls",e->virtual_calls},{"host_functions_through_guest_pointers",e->host_functions},
        {"landing_pads_entered",e->landings},{"malloc",e->allocations},{"free",e->frees},{"lock_prefixed_instructions",e->locks},{"exit_functions_registered",e->exits},{"critical_section_enters",e->sections}};
    for(auto &c:counts)fprintf(f," \"%s\": %llu,\n",c.name,(JournalU)c.n);
    fprintf(f," \"host_sync_objects\": %d,\n \"cpuid_uses\": %llu,\n \"host_cxx_exceptions_observed\": %lld,\n \"host_cxx_exceptions_in_guest\": %lld,\n \"guest_threads\": %u,\n",e->sync_objects,(JournalU)e->cpuid,(long long)e->exceptions,(long long)e->exceptions_in_guest,e->thread_count);
    fprintf(f," \"calls_through_import_address_table\": %llu,\n \"guest_to_native_virtual_calls\": %llu,\n \"native_to_guest_calls\": %llu,\n \"uncaught_exception_calls\": %llu,\n",(JournalU)e->import_table,(JournalU)e->to_native,(JournalU)e->from_native,(JournalU)e->uncaught);
    journal_trace(f,e);fputs(" \"threads\": [",f);
    for(uint32_t i=0;i<e->thread_count;++i){const auto &t=e->threads[i];
        fprintf(f,"%s\n  {\"id\": %d, \"function_entries\": %llu, \"guest_calls_from_host\": %llu, \"max_guest_stack_bytes\": %llu, \"throws\": %llu, \"catches\": %llu, \"cleanup_funclets\": %llu, \"exceptions_to_host\": %llu, \"violations\": %llu, ",
            i?",":"",t.id,(JournalU)t.entries,(JournalU)t.guest_calls,(JournalU)t.stack_used,(JournalU)t.throws,(JournalU)t.catches,(JournalU)t.cleanups,(JournalU)t.escaped,(JournalU)t.violations);
        fprintf(f,"\"unwinder_self_test\": {\"enabled\": %s, \"walks\": %llu, \"frames_checked\": %llu, \"frames_in_chained_records\": %llu, \"leaf_frames\": %llu, \"mismatches\": %llu}, \"stack\": ",
            yes(e->self_test),(JournalU)t.walks,(JournalU)t.frames,(JournalU)t.chained,(JournalU)t.leaf,(JournalU)t.mismatches);
        journal_stack(f,t.stack);fputc('}',f);}
    fputs("\n ],\n \"imports\": [",f);
    for(uint32_t i=0;i<e->import_count;++i){const auto &x=e->imports[i];
        fprintf(f,"%s\n  {\"module\": \"%s\", \"name\": ",i?",":"",x.module);journal_text(f,x.name);
        fprintf(f,", \"iat_rva\": \"0x%x\", \"policy\": \"%s\", \"calls\": %llu, \"order\": %llu, \"first_return_rva\": \"0x%llx\", \"first_function\": \"0x%x\", \"first_thread\": %d, \"first_args\": [\"0x%llx\", \"0x%llx\", \"0x%llx\", \"0x%llx\"]}",
            x.slot,x.policy,(JournalU)x.calls,(JournalU)x.order,rva(x.first_return),p->host.function_of(x.first_return),x.thread,(JournalU)x.arguments[0],(JournalU)x.arguments[1],(JournalU)x.arguments[2],(JournalU)x.arguments[3]);}
    fputs("\n ],\n \"dynamic_bindings\": [",f);
    for(uint32_t i=0;i<e->binding_count;++i){const auto &x=e->bindings[i];fprintf(f,"%s\n  {\"module\": \"%s\", \"name\": ",i?",":"",x.module);journal_text(f,x.name);
        fprintf(f,", \"policy\": \"%s\", \"calls\": %llu, \"first_return_rva\": \"0x%llx\"}",x.policy,(JournalU)x.calls,rva(x.first_return));}
    fputs("\n ],\n \"headless_renderer_answers\": false,\n \"window_procedure_rva\": \"0x0\",\n \"gl_names_requested\": [],\n \"named_objects\": [\n ],\n \"refused_process_starts\": [",f);
    for(size_t i=0;i<p->processes.size();++i){if(i)fputs(", ",f);journal_text(f,p->processes[i].c_str());}
    fputs("],\n \"filesystem\": {\"read_only_root\": \"\", \"writable_root\": \"\", \"operations\": [",f);
    for(size_t i=0;i<p->files.size();++i){const auto &x=p->files[i];fprintf(f,"%s\n  {\"op\": \"%s\", \"path\": ",i?",":"",x.op.c_str());journal_text(f,x.path.c_str());
        fprintf(f,", \"root\": \"%s\", \"result\": ",JOURNAL_WHERE[x.where]);journal_text(f,x.result.c_str());fprintf(f,", \"return_rva\": \"0x%llx\", \"function\": \"0x%x\"}",rva(x.from),p->host.function_of(x.from));}
    fputs("\n ], \"files\": [\n ]}\n}\n",f);
    const bool good=!ferror(f);return !fclose(f)&&good;
}
static bool journal_executed(const fgo_journal *p){
    FILE *f=fopen((p->directory+"/boot_executed.tsv").c_str(),"wb");if(!f)return false;
    fputs("order\trva\tentries\tentries_before_main\n",f); /* last column: -1 when main was never entered */
    for(size_t i=0;i<p->first.size();++i)fprintf(f,"%llu\t%x\t%u\t%lld\n",(JournalU)i+1,p->first[i],__atomic_load_n(&p->host.entries[p->first[i]],__ATOMIC_RELAXED),p->at_main.empty()?-1LL:i<p->at_main.size()?(long long)p->at_main[i]:0LL);
    const bool good=!ferror(f);return !fclose(f)&&good;
}
uint32_t fgo_journal_finish(fgo_journal *p,const fgo_journal_end *e){std::lock_guard<std::mutex> lock(p->guard);const bool run=journal_run(p,e);return journal_executed(p)&&run;}
