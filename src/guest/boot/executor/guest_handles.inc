/* The image's Win32 file handles, global blocks and sort (see whole_boot.cpp, which includes this without the Rust library;
   tests/handles_compare.cpp compares it with src/runtime-rs/src/guest/handles.rs). */
#define FILE_TOKEN_BASE 0x00007E5A00000000ULL
struct PortableFile {fgo_boot_file *file=nullptr;u64 bytes=0,position=0;bool open=false,overlapped=false;u64 reads=0,read_bytes=0;std::string guest;};
static std::vector<PortableFile*> portable_files;
static PortableFile *portable_file_of(u64 handle){
    if(handle<FILE_TOKEN_BASE||handle>=FILE_TOKEN_BASE+0x100000000ULL||(handle&3))return nullptr;
    u64 index=(handle-FILE_TOKEN_BASE)>>2;return index<portable_files.size()&&portable_files[index]->open?portable_files[index]:nullptr;
}
static void portable_create_file_a(GT *t,cpu_t *s){
    char path[4096];u32 access=R32(RDX),disposition=(u32)M64(R64(RSP)+0x20),flags=(u32)M64(R64(RSP)+0x28); /* adapters run with the return address already popped */
    if(!portable_file_string(s,R64(RCX),path,sizeof path)){SetLastError(ERROR_INVALID_NAME);R64(RAX)=(u64)-1;return;}
    if(access!=0x80000000u||disposition!=3||(flags&~0x48000080u))portable_file_stop(t,s,"C18 file open other than read-only existing is not served yet");
    std::lock_guard<std::mutex> lock(portable_boot->file_guard);
    fgo_boot_file_info info={};
    fgo_boot_file *file=fgo_boot_files_stat(portable_boot->desc.files,path,&info)?nullptr:fgo_boot_files_open(portable_boot->desc.files,path,"rb");
    static u32 logged;
    if(logged<200){++logged;blogf("FS CreateFileA \"%s\" flags=%x -> %s (from %llx)",path,flags,file?"opened":"not found",rva_or(t->cur_ret));}
    if(!file){SetLastError(errno==EACCES?ERROR_ACCESS_DENIED:ERROR_FILE_NOT_FOUND);R64(RAX)=(u64)-1;return;}
    auto entry=new PortableFile;entry->file=file;entry->bytes=info.bytes;entry->open=true;entry->overlapped=(flags&0x40000000u)!=0;entry->guest=path;
    portable_files.push_back(entry);SetLastError(0);R64(RAX)=FILE_TOKEN_BASE+((u64)(portable_files.size()-1)<<2);
}
static u64 portable_file_read_at(cpu_t *s,PortableFile *f,u64 offset,u64 address,u64 bytes){
    u64 done=0;unsigned char data[65536];
    if(fgo_boot_files_seek(f->file,(int64_t)offset,0))return 0;
    while(done<bytes){u64 amount=bytes-done>sizeof data?sizeof data:bytes-done,got=fgo_boot_files_read(f->file,data,1,amount);
        for(u64 n=0;n<got;){unsigned count=(unsigned)(got-n>16?16:got-n);if(fgo_boot_memory_write_bytes((void*)(address+done+n),data+n,count))portable_memory_failure(s,"file read target span unavailable",0);n+=count;}
        done+=got;if(got!=amount)break;}
    f->position=offset+done;f->reads++;f->read_bytes+=done;return done;
}
static void portable_read_file(GT *t,cpu_t *s){
    u64 handle=R64(RCX),address=R64(RDX),count_out=R64(R9_),record=M64(R64(RSP)+0x20);u32 bytes=R32(R8_);
    std::unique_lock<std::mutex> lock(portable_boot->file_guard);
    PortableFile *f=portable_file_of(handle);
    if(!f){lock.unlock();portable_file_stop(t,s,"C18 ReadFile on a handle the file backend did not open");}
    if(!address&&bytes){SetLastError(ERROR_INVALID_PARAMETER);R64(RAX)=0;return;}
    u64 offset=record?((u64)(u32)M32(record+0x10)|((u64)(u32)M32(record+0x14)<<32)):f->position;
    u64 done=bytes?portable_file_read_at(s,f,offset,address,bytes):0;
    lock.unlock();
    if(count_out)fgo_lift_memory_write(s,count_out,4,done);
    if(record){
        /* OVERLAPPED: Internal status, InternalHigh byte count, offset pair, event. */
        bool end=bytes&&!done;
        fgo_lift_memory_write(s,record,8,end?0xC0000011ULL:0);fgo_lift_memory_write(s,record+8,8,done);
        u64 event=M64(record+0x18);if(event&&!guest_event_set(event)){portable_file_stop(t,s,"C18 completion event of a positioned read is not a live event");}
        if(end){SetLastError(ERROR_HANDLE_EOF);R64(RAX)=0;return;}
    }
    SetLastError(0);R64(RAX)=1;
}
static void portable_get_overlapped_result(GT *t,cpu_t *s){
    u64 handle=R64(RCX),record=R64(RDX),count_out=R64(R8_);
    {std::lock_guard<std::mutex> lock(portable_boot->file_guard);if(!portable_file_of(handle)||!record||!count_out){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=0;return;}}
    u64 status=M64(record),done=M64(record+8);fgo_lift_memory_write(s,count_out,4,done);
    if(status){SetLastError(status==0xC0000011ULL?ERROR_HANDLE_EOF:ERROR_IO_INCOMPLETE);R64(RAX)=0;return;}
    SetLastError(0);R64(RAX)=1;
}
static void portable_get_file_size_ex(GT *t,cpu_t *s){
    std::lock_guard<std::mutex> lock(portable_boot->file_guard);PortableFile *f=portable_file_of(R64(RCX));
    if(!f||!R64(RDX)){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=0;return;}
    fgo_lift_memory_write(s,R64(RDX),8,f->bytes);SetLastError(0);R64(RAX)=1;
}
static void portable_get_file_size(GT *t,cpu_t *s){
    std::lock_guard<std::mutex> lock(portable_boot->file_guard);PortableFile *f=portable_file_of(R64(RCX));
    if(!f){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=0xffffffffu;return;}
    if(R64(RDX))fgo_lift_memory_write(s,R64(RDX),4,f->bytes>>32);SetLastError(0);R64(RAX)=(u32)f->bytes;
}
static void portable_set_file_pointer_ex(GT *t,cpu_t *s){
    std::lock_guard<std::mutex> lock(portable_boot->file_guard);PortableFile *f=portable_file_of(R64(RCX));u32 method=R32(R9_);
    if(!f||method>2){SetLastError(ERROR_INVALID_HANDLE);R64(RAX)=0;return;}
    i64 base=method==0?0:method==1?(i64)f->position:(i64)f->bytes,target=base+(i64)R64(RDX);
    if(target<0){SetLastError(ERROR_NEGATIVE_SEEK);R64(RAX)=0;return;}
    f->position=(u64)target;if(R64(R8_))fgo_lift_memory_write(s,R64(R8_),8,f->position);SetLastError(0);R64(RAX)=1;
}
static bool portable_file_close(u64 handle){
    std::lock_guard<std::mutex> lock(portable_boot->file_guard);PortableFile *f=portable_file_of(handle);if(!f)return false;
    fgo_boot_files_close(f->file);f->file=nullptr;f->open=false;return true;
}
static bool portable_file_token(u64 handle){return handle>=FILE_TOKEN_BASE&&handle<FILE_TOKEN_BASE+0x100000000ULL;}
static void portable_files_end(fgo_whole_boot *p){
    {std::lock_guard<std::mutex> lock(p->file_guard);for(auto f:portable_files){if(f->open&&f->file)fgo_boot_files_close(f->file);delete f;}portable_files.clear();}
}
/* GlobalAlloc / GlobalFree / GlobalSize: fixed blocks only (flags 0 or zero-init),
   which is all the image asks for. Blocks are owned host heap memory with a size
   record; a moveable block or a foreign pointer stops the run. */
static std::mutex portable_global_guard;
static std::unordered_map<u64,u64> portable_global_blocks;
static void portable_global_alloc(GT *t,cpu_t *s){
    u32 flags=R32(RCX);u64 bytes=R64(RDX);
    if(flags&~0x40u){snprintf(stop.symbol,sizeof stop.symbol,"KERNEL32.dll!GlobalAlloc");stop.ret=t->cur_ret;guest_abort(s,"moveable or discardable global block is not served",flags);}
    void *block=flags&0x40?calloc(1,bytes?bytes:1):malloc(bytes?bytes:1);
    if(block){std::lock_guard<std::mutex> lock(portable_global_guard);portable_global_blocks[(u64)block]=bytes;}
    R64(RAX)=(u64)block;
}
static void portable_global_free(GT *t,cpu_t *s){
    u64 block=R64(RCX);if(!block){R64(RAX)=0;return;}
    {std::lock_guard<std::mutex> lock(portable_global_guard);auto it=portable_global_blocks.find(block);
        if(it==portable_global_blocks.end()){R64(RAX)=block;return;}portable_global_blocks.erase(it);}
    free((void*)block);R64(RAX)=0;
}
static void portable_global_size(GT *,cpu_t *s){
    std::lock_guard<std::mutex> lock(portable_global_guard);auto it=portable_global_blocks.find(R64(RCX));R64(RAX)=it==portable_global_blocks.end()?0:it->second;
}
/* void qsort(base, count, size, compare): the comparator is guest code, called once
   per comparison. A bottom-up merge sort over an owned copy; the order of equal
   elements is unspecified by the contract. */
static void portable_qsort(GT *t,cpu_t *s){
    u8 *base=(u8*)R64(RCX);size_t count=(size_t)R64(RDX),size=(size_t)R64(R8_);u64 compare=R64(R9_),ret=t->cur_ret;
    if(count<2||!size)return;
    if(!base||!compare||count>SIZE_MAX/size){snprintf(stop.symbol,sizeof stop.symbol,"qsort");stop.ret=ret;guest_abort(s,"qsort arguments outside the served contract",0);}
    std::vector<u8> scratch(count*size);u8 *from=base,*to=scratch.data();
    for(size_t width=1;width<count;width*=2){
        for(size_t low=0;low<count;low+=2*width){size_t mid=low+width<count?low+width:count,high=low+2*width<count?low+2*width:count,a=low,b=mid,out=low;
            while(a<mid&&b<high){u64 r=0;if(geh_callback(s,ret,compare,(u64)(from+b*size),(u64)(from+a*size),0,0,&r)){snprintf(stop.symbol,sizeof stop.symbol,"qsort");stop.ret=ret;guest_abort(s,"guest comparator threw across qsort",0);}
                if((i32)r<0)memcpy(to+out++*size,from+b++*size,size);else memcpy(to+out++*size,from+a++*size,size);}
            while(a<mid)memcpy(to+out++*size,from+a++*size,size);
            while(b<high)memcpy(to+out++*size,from+b++*size,size);}
        std::swap(from,to);}
    if(from!=base)memcpy(base,from,count*size);
}
