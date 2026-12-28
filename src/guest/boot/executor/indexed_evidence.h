/* Private PORTABLE diagnostic observer. No guest writes or GL queries/dispatch.
   Included after the existing stream binding telemetry in whole_boot.cpp. */
static void indexed_hex(FILE *f,u64 value){fprintf(f,"\"0x%llx\"",value);}
template<class W> static void indexed_args_json(FILE *f,const W *a,unsigned n){ /* u64 or uint64_t words */
    fprintf(f,"[");for(unsigned i=0;i<n;++i){if(i)fprintf(f,",");indexed_hex(f,a[i]);}fprintf(f,"]");
}
static void indexed_operation_json(FILE *f,const IndexedOperationEvidence &o){
    fprintf(f,"{\"operation\":");json_str(f,o.name?o.name:"");
    fprintf(f,",\"returnRva\":");indexed_hex(f,o.ret);
    fprintf(f,",\"functionRva\":");indexed_hex(f,fn_containing(GUEST_IMAGE_BASE+o.ret));
    fprintf(f,",\"rawArguments\":");indexed_args_json(f,o.args,6);fprintf(f,"}");
}
static void indexed_bindings_json(FILE *f,const std::vector<IndexedBindingEvidence> &bindings){
    fprintf(f,"[");for(size_t i=0;i<bindings.size();++i){const auto &b=bindings[i];if(i)fprintf(f,",");
        fprintf(f,"{\"operation\":");json_str(f,b.name);fprintf(f,",\"key\":[");indexed_hex(f,b.key0);
        fprintf(f,",");indexed_hex(f,b.key1);fprintf(f,"],\"rawGuestArguments\":");indexed_args_json(f,b.args,6);
        fprintf(f,",\"returnRva\":");indexed_hex(f,b.ret);fprintf(f,"}");}fprintf(f,"]");
}
static void portable_indexed_observe_operation(cpu_t *s,const char *name,u32 key,const fgo_stream_args &a,u64 ret){
    auto p=portable_boot;if(gt_of(s)!=p->main)return;
    auto &o=p->indexed_operations[p->indexed_operation_next];o={name,(u32)rva_or(ret),{}};
    memcpy(o.args,a.i,sizeof o.args);p->indexed_operation_next=(p->indexed_operation_next+1)%8;
    if(p->indexed_operation_count<8)++p->indexed_operation_count;
    /* The binding key of the operation (FGO_BINDS_*, guest_commands.h). The same operation with the same key replaces its entry. */
    u64 k0=0,k1=0;
    switch(key){
    case FGO_BINDS_ACTIVE_TEXTURE:p->indexed_active_texture=a.i[0];p->indexed_active_texture_known=true;break;
    case FGO_BINDS_NOTHING:break;
    case FGO_BINDS_FIRST:k0=a.i[0];break;
    case FGO_BINDS_BOTH:k0=a.i[0];k1=a.i[1];break;
    case FGO_BINDS_TEXTURE:k0=p->indexed_active_texture_known?p->indexed_active_texture:UINT64_MAX;k1=a.i[0];break;
    default:return;
    }
    /* Exact lookup of (operation, key): open addressing over at most 128 entries. An operation's name is the one pointer of
       its slot-table entry, so the pointer identifies it; the string is still compared for a name seen through two pointers. */
    u64 h=(u64)(uintptr_t)name*0x9e3779b97f4a7c15ull^k0*0xc2b2ae3d27d4eb4full^k1*0x165667b19e3779f9ull;h^=h>>29;
    unsigned at=(unsigned)h&511;
    for(;p->indexed_binding_index[at];at=(at+1)&511){
        auto &b=p->indexed_bindings[p->indexed_binding_index[at]-1u];
        if(b.key0==k0&&b.key1==k1&&(b.name==name||!strcmp(b.name,name))){memcpy(b.args,a.i,sizeof b.args);b.ret=(u32)rva_or(ret);return;}
    }
    if(p->indexed_bindings.size()==128){p->indexed_bindings_truncated=true;return;}
    IndexedBindingEvidence b={name,k0,k1,{},(u32)rva_or(ret)};memcpy(b.args,a.i,sizeof b.args);p->indexed_bindings.push_back(b);
    p->indexed_binding_index[at]=(uint16_t)p->indexed_bindings.size();
}
static void indexed_ownership_json(FILE *f,u64 address,u64 bytes){
    auto p=portable_boot;
    if(address>=p->image.base&&bytes<=p->image.bytes&&address-p->image.base<=p->image.bytes-bytes){
        fprintf(f,"{\"region\":\"guest_image_static\",\"section\":");const char *section="headers_or_gap";
        for(unsigned i=0;i<p->image.section_count;++i){auto &x=p->image.sections[i];u64 start=p->image.base+x.rva;
            u64 size=x.vsize>x.rsize?x.vsize:x.rsize;if(address>=start&&bytes<=size&&address-start<=size-bytes){section=x.name;break;}}
        json_str(f,section);fprintf(f,"}");return;
    }
    AcquireSRWLockShared(&threads_lock);
    for(auto t:all_threads)if(t->stack&&address>=(u64)t->stack&&bytes<=STACK_SIZE&&address-(u64)t->stack<=STACK_SIZE-bytes){
        fprintf(f,"{\"region\":\"guest_stack\",\"guestThread\":%d,\"base\":",t->id);indexed_hex(f,(u64)t->stack);
        fprintf(f,",\"bytes\":%u}",STACK_SIZE);ReleaseSRWLockShared(&threads_lock);return;}
    ReleaseSRWLockShared(&threads_lock);
    fprintf(f,"{\"region\":\"unknown\",\"heapOwnership\":\"not tracked in fast allocation mode\",\"translatedPoolOwnership\":\"unresolved\"}");
}
static void indexed_array_json(FILE *f,const char *name,const fgo_indexed_diagnostic_array &a,const uint8_t *raw,
                               const fgo_indexed_diagnostic &d,unsigned array){
    const auto &v=a.span;fprintf(f,"{\"name\":");json_str(f,name);fprintf(f,",\"address\":");indexed_hex(f,v.address);
    fprintf(f,",\"elementBytes\":%u,\"requiredBytes\":%u,\"bytesCaptured\":%u,\"aligned\":%s,\"addressModuloWidth\":%llu,",
        a.element_bytes,a.required_bytes,a.bytes_read,a.aligned?"true":"false",(unsigned long long)(v.address%a.element_bytes));
    fprintf(f,"\"probeStatus\":%u,\"spanStatus\":%u,\"readStatus\":%u,\"mapped\":%s,\"readable\":%s,\"contiguousReadableBytes\":%llu,\"contiguousSpanTruncated\":%s,",
        a.probe_status,a.span_status,a.read_status,v.mapped?"true":"false",v.readable?"true":"false",(unsigned long long)v.contiguous_bytes,v.contiguous_truncated?"true":"false");
    fprintf(f,"\"regionBase\":");indexed_hex(f,v.region_base);fprintf(f,",\"regionBytes\":%llu,\"allocationBase\":",(unsigned long long)v.region_bytes);
    indexed_hex(f,v.allocation_base);fprintf(f,",\"protection\":%u,\"pageSize\":%u,\"pageOffset\":%llu,\"ownership\":",v.protect,v.page_size,(unsigned long long)(v.page_size?v.address%v.page_size:0));
    indexed_ownership_json(f,v.address,a.required_bytes);
    fprintf(f,",\"regionsCoveringRequestedBytes\":[");u64 at=v.address,end=at;unsigned regions=0;
    if(at&&a.required_bytes<=UINT64_MAX-at)end=at+a.required_bytes;
    while(at<end&&regions<16){MEMORY_BASIC_INFORMATION region={};if(!VirtualQuery((void*)at,&region,sizeof region))break;
        u64 base=(u64)region.BaseAddress;if(region.RegionSize>UINT64_MAX-base)break;u64 next=base+region.RegionSize;if(next<=at)break;
        if(regions++)fprintf(f,",");fprintf(f,"{\"base\":");indexed_hex(f,base);fprintf(f,",\"bytes\":%llu,\"state\":%lu,\"protection\":%lu}",(u64)region.RegionSize,(unsigned long)region.State,(unsigned long)region.Protect);at=next;
    }
    fprintf(f,"],\"rawHex\":\"");for(unsigned i=0;i<a.bytes_read;++i)fprintf(f,"%02x",raw[i]);fprintf(f,"\",\"decodedValues\":[");
    if(!d.capture_status&&a.bytes_read==a.required_bytes&&!a.read_status&&!a.span_status&&!a.probe_status)
        for(unsigned i=0;i<a.required_bytes/a.element_bytes;++i){if(i)fprintf(f,",");if(array==1)indexed_hex(f,d.indices_u64[i]);else fprintf(f,"%d",array==0?d.count_i32[i]:d.base_i32[i]);}
    fprintf(f,"]");
    if(array==1){fprintf(f,",\"valueAppearance\":[");
        if(!d.capture_status&&a.bytes_read==a.required_bytes&&!a.read_status&&!a.span_status&&!a.probe_status)for(unsigned i=0;i<a.required_bytes/a.element_bytes;++i){u64 x=d.indices_u64[i];
            const char *kind=!x?"null":x<=UINT32_MAX?"small_integer_offset_candidate":in_image(x)?"mapped_guest_image_address_candidate":"other";
            if(i)fprintf(f,",");json_str(f,kind);}fprintf(f,"],\"appearanceCriteria\":\"null=0; small integer=1..UINT32_MAX; image candidate=in mapped image; other unresolved. No values converted or dereferenced.\"");}
    fprintf(f,"}");
}
static void indexed_uniform_json(FILE *f){std::vector<char> text(8192);fgo_witness_uniforms(guest_witness.it,text.data(),(uint32_t)text.size());fputs(text.data(),f);}
static void portable_indexed_failure_evidence(cpu_t *s,const fgo_stream_args &args,u64 ret,u32 slot){
    auto p=portable_boot;if(gt_of(s)!=p->main)return;
    const auto prior_stop=stop;
    /* Known guest ABI widths only; this capture does not change the live snapshot contract. */
    fgo_indexed_diagnostic_request request={3,(u32)args.i[0],(u32)args.i[2],(u32)args.i[4],{args.i[1],args.i[3],args.i[5]},FGO_UNAVAILABLE};
    fgo_indexed_diagnostic_callbacks callbacks={nullptr,fgo_indexed_probe_win32,fgo_indexed_read_win32};
    fgo_indexed_diagnostic d={};fgo_indexed_diagnostic_capture(&request,&callbacks,&d);
    char path[1200];snprintf(path,sizeof path,"%s/portable-indexed-draw-evidence.json",work_dir);FILE *f=fopen(path,"wb");
    if(!f){blogf("portable.indexed_evidence file unavailable; original blocker preserved");stop=prior_stop;return;}
    fprintf(f,"{\"schema\":\"fgoac.portable-indexed-diagnostic/1\",\"profile\":\"PORTABLE\",\"call\":{\"operation\":\"glMultiDrawElementsBaseVertex\",\"functionRva\":");
    indexed_hex(f,fn_containing(ret));fprintf(f,",\"returnRva\":");indexed_hex(f,rva_or(ret));
    fprintf(f,",\"callInstructionRva\":\"0xbff826\",\"callInstructionBasis\":\"pinned bff7d0 translated caller; CPU has no instruction-PC field\",\"returnPc\":");indexed_hex(f,ret);
    fprintf(f,",\"slotRva\":");indexed_hex(f,slot);fprintf(f,",\"mode\":%u,\"indexType\":%u,\"drawcount\":%u,\"rawArguments\":",request.mode,request.type,request.batch_count);
    indexed_args_json(f,args.i,6);fprintf(f,"},\"registers\":{");
    const char *names[]={"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
    const unsigned offsets[]={RAX,RCX,RDX,RBX,RSP,RBP,RSI,RDI,R8_,R9_,0x90,0x98,R12_,R13_,R14_,R15_};
    for(unsigned i=0;i<16;++i){if(i)fprintf(f,",");json_str(f,names[i]);fprintf(f,":");indexed_hex(f,R64(offsets[i]));}
    fprintf(f,"},\"argumentVectorRegistersLow64\":");indexed_args_json(f,args.x,4);
    fprintf(f,",\"stackArguments\":[{\"offsetFromCalleeRsp\":40,\"address\":");indexed_hex(f,R64(RSP)+0x28);
    fprintf(f,",\"value\":");indexed_hex(f,args.i[4]);fprintf(f,"},{\"offsetFromCalleeRsp\":48,\"address\":");indexed_hex(f,R64(RSP)+0x30);
    fprintf(f,",\"value\":");indexed_hex(f,args.i[5]);fprintf(f,"}],\"drawcountSource\":\"bfb8f4 loads u32 into RAX; bfb8f8 stores pre-call stack+0x20 (callee+0x28); saved RAX unchanged before GL call\",");
    fprintf(f,"\"captureStatus\":%u,\"probeCalls\":%u,\"readCalls\":%u,\"arrays\":[",d.capture_status,d.probe_calls,d.read_calls);
    const char *array_names[]={"count","indices","basevertex"};const uint8_t *raw[]={d.count_raw,d.indices_raw,d.base_raw};
    for(unsigned i=0;i<3;++i){if(i)fprintf(f,",");indexed_array_json(f,array_names[i],d.arrays[i],raw[i],d,i);}fprintf(f,"],\"context\":{");
    fprintf(f,"\"modeMain\":%u,\"modeSub\":%u,\"modeMainPhase\":%u,\"modeSubPhase\":%u,\"selectorEntered\":%s,\"selectorTaskState\":\"not independently mapped\",\"loopPass\":%u,\"previousFunctionEntries\":[",
        p->stats.modeMain,p->stats.modeSub,p->stats.modeMainPhase,p->stats.modeSubPhase,p->stats.portableSelector?"true":"false",hits[0x279f50]);
    for(unsigned i=0;i<p->indexed_entry_count;++i){auto &e=p->indexed_entries[(p->indexed_entry_next+8-p->indexed_entry_count+i)%8];if(i)fprintf(f,",");
        fprintf(f,"{\"rva\":");indexed_hex(f,e.rva);fprintf(f,",\"entrySp\":");indexed_hex(f,e.sp);fprintf(f,"}");}
    fprintf(f,"],\"entryHistoryMeaning\":\"last eight translated function arrivals on main guest thread; arrivals can be calls or tail transfers\",\"shadowFunctions\":");write_stack(f,p->main);
    fprintf(f,",\"previousSuccessfulGlCalls\":[");for(unsigned i=0;i<p->indexed_operation_count;++i){if(i)fprintf(f,",");indexed_operation_json(f,p->indexed_operations[(p->indexed_operation_next+8-p->indexed_operation_count+i)%8]);}
    fprintf(f,"],\"nextCall\":\"NOT EXECUTED; explicit blocker retained\"},\"renderer\":{\"observation\":\"most recent successful guest binding commands per operation/key; no native state queries\",\"bindingsTruncated\":%s,\"bindings\":",p->indexed_bindings_truncated?"true":"false");
    indexed_bindings_json(f,p->indexed_bindings);fprintf(f,",\"uniformRangesAlreadyExposed\":");indexed_uniform_json(f);
    fprintf(f,",\"textureLimit\":\"bindless tokens and array/multibind contents not decoded; unobserved bindings remain unknown\"},\"earlierAcceptedCall\":{");
    fprintf(f,"\"distinctCall\":true,\"source\":\"first earlier accepted indexed draw in this run; matches separate indexed-draw-boundary.json\",\"observed\":%s,\"call\":",p->indexed_earlier_seen?"true":"false");
    indexed_operation_json(f,p->indexed_earlier);fprintf(f,",\"bindings\":");indexed_bindings_json(f,p->indexed_earlier_bindings);
    fprintf(f,"},\"safety\":{\"liveSnapshotLimit\":512,\"guestMemoryWrittenByCapture\":false,\"guestCpuModifiedByCapture\":false,\"nativeGlQueriesByCapture\":0,\"nativeFailedDrawDispatched\":false,\"blocker\":\"ORDINARY_RUNTIME_BLOCKER / C16.indexed-control-snapshot\",\"lifetimeGuarantee\":false,\"wholeArrayAtomicSnapshot\":false,\"spanMeaning\":\"OS-readable at probe time; bounded coherent chunks revalidated before reads; ownership/lifetime not implied\"}}\n");
    int failed=ferror(f);if(fclose(f))failed=1;
    blogf("portable.indexed_evidence capture status=%u writeFailed=%d; original blocker retained",d.capture_status,failed);
    stop=prior_stop;
}
