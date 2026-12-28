/* The image's file calls (see whole_boot.cpp, which includes this without the Rust library;
   tests/guest_files_compare.cpp compares it with src/runtime-rs/src/guest/files.rs). */
static bool portable_file_span(u64 address,u64 size,u64 count,u64 *bytes) {
    if(!size||!count){*bytes=0;return true;}
    if(count>SIZE_MAX/size){errno=EINVAL;return false;}*bytes=size*count;
    if(!address||*bytes>UINT64_MAX-address){errno=EINVAL;return false;}return true;
}
static void portable_stat(GT *t,cpu_t *s) {
    char path[4096];unsigned char data[FGO_BOOT_STAT64_BYTES];int r=-1;
    if(portable_file_string(s,R64(RCX),path,sizeof path)&&R64(RDX)){
        {std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_file_stat64(portable_boot->desc.files,path,data,sizeof data);if(r)guest_errno_from_host();}
        if(!r)portable_file_copy_out(s,R64(RDX),data,sizeof data);
        fs_log(t,"stat",path,FS_RO,r?"failed":"found");
    }else if(!R64(RDX))errno=EINVAL;R64(RAX)=(u32)r;
}
static void portable_mkdir(GT *,cpu_t *s) { char path[4096];int r=-1;if(portable_file_string(s,R64(RCX),path,sizeof path)){std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_files_mkdir(portable_boot->desc.files,path);}if(r)guest_errno_from_host();R64(RAX)=(u32)r; }
static void portable_remove(GT *,cpu_t *s) { char path[4096];int r=-1;if(portable_file_string(s,R64(RCX),path,sizeof path)){std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_files_remove(portable_boot->desc.files,path);}if(r)guest_errno_from_host();R64(RAX)=(u32)r; }
static void portable_rmdir(GT *,cpu_t *s) { char path[4096];int r=-1;if(portable_file_string(s,R64(RCX),path,sizeof path)){std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_files_rmdir(portable_boot->desc.files,path);}if(r)guest_errno_from_host();R64(RAX)=(u32)r; }
/* BOOL MoveFileExA(from, to, flags) on rooted paths: the image saves a settings file as "<name>.tmp" and moves it
   over "<name>" with MOVEFILE_WRITE_THROUGH. Other flags (delayed or copying moves) are an explicit stop. */
static void portable_move_file_ex_a(GT *t,cpu_t *s){
    const uint32_t flags=R32(R8_);
    if(flags&~(uint32_t)(MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){blogf("SERVICE MoveFileExA flags %x from %llx are not provided",flags,rva_or(t->cur_ret));portable_unavailable(t,s);return;}
    char from[4096],to[4096];uint32_t error=ERROR_INVALID_PARAMETER;int r=-1;
    if(portable_file_string(s,R64(RCX),from,sizeof from)&&portable_file_string(s,R64(RDX),to,sizeof to)){
        std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_files_move(portable_boot->desc.files,from,to,flags,&error);
        blogf("FILES MoveFileExA \"%s\" -> \"%s\" flags=%x: %s (error %u)",from,to,flags,r?"failed":"moved",r?error:0u);
    }
    if(r)SetLastError(error);R64(RAX)=r?0:1;
}
static void portable_rename(GT *,cpu_t *s) { char from[4096],to[4096];int r=-1;if(portable_file_string(s,R64(RCX),from,sizeof from)&&portable_file_string(s,R64(RDX),to,sizeof to)){std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_files_rename(portable_boot->desc.files,from,to);}if(r)guest_errno_from_host();R64(RAX)=(u32)r; }
/* owned runtime: a guest FILE is a stream of guest_stdio.h over a descriptor the file backend opened (same resolution and
   copy-on-write rules as its own streams); file_guard held */
/* FGO_TRACE_OWNED_FILES=1: each owned fopen and fread is written to the boot trace (a diagnostic of the owned stdio) */
static bool owned_file_trace(){static const bool on=[]{const char *v=getenv("FGO_TRACE_OWNED_FILES");return v&&!strcmp(v,"1");}();return on;}
#ifndef _WIN32
/* a file of the game archive (PS4 package): the stream reads it through the file provider's archive tokens */
static long long archived_os_write(intptr_t,const void *,size_t){errno=EBADF;return -1;}
static const gstdio::Os ARCHIVED_OS={fgo_boot_files_archived_read,archived_os_write,fgo_boot_files_archived_seek,fgo_boot_files_archived_close};
#endif
static u64 owned_fopen(const char *path,const char *mode){
    int fd=-1;if(fgo_boot_files_open_descriptor(portable_boot->desc.files,path,mode,&fd)){
#ifndef _WIN32
        intptr_t token=-1;
        if(errno==ENOTSUP&&!fgo_boot_files_open_archived(portable_boot->desc.files,path,mode,&token)){
            void *stream=gstdio::open(token,mode,ARCHIVED_OS);
            if(!stream){fgo_boot_files_archived_close(token);errno=EINVAL;return 0;}
            if(owned_file_trace())blogf("portable.owned_file fopen %s mode=%s archived token=%llx stream=%p",path,mode,(unsigned long long)token,stream);
            return (u64)(uintptr_t)stream;}
#endif
        if(owned_file_trace())blogf("portable.owned_file fopen %s mode=%s failed errno=%d",path,mode,errno);return 0;}
    void *stream=gstdio::open((intptr_t)fd,mode);
    if(!stream){gstdio::host_os().close((intptr_t)fd);errno=EINVAL;return 0;}
    if(owned_file_trace())blogf("portable.owned_file fopen %s mode=%s fd=%d stream=%p",path,mode,fd,stream);
    return (u64)(uintptr_t)stream;
}
static void portable_fopen(GT *,cpu_t *s) { char path[4096],mode[64];u64 result=0;if(portable_file_string(s,R64(RCX),path,sizeof path)&&portable_file_string(s,R64(RDX),mode,sizeof mode)){std::lock_guard<std::mutex> lock(portable_boot->file_guard);
    if(owned_runtime)result=owned_fopen(path,mode);else{auto f=fgo_boot_files_open(portable_boot->desc.files,path,mode);result=(u64)(f?fgo_boot_files_borrow_native_file(f):nullptr);}}
    if(!result)guest_errno_from_host();R64(RAX)=result; }
static void portable_fopen_s(GT *,cpu_t *s) {
    char path[4096],mode[64];u64 result=0;int error=EINVAL;
    if(R64(RCX)&&portable_file_string(s,R64(RDX),path,sizeof path)&&portable_file_string(s,R64(R8_),mode,sizeof mode)){
        std::lock_guard<std::mutex> lock(portable_boot->file_guard);
        if(owned_runtime){result=owned_fopen(path,mode);error=result?0:gcrt::ucrt_errno(errno);}
        else{auto f=fgo_boot_files_open(portable_boot->desc.files,path,mode);result=(u64)(f?fgo_boot_files_borrow_native_file(f):nullptr);error=f?0:errno;}
    }else{if(R64(RCX))error=errno;else errno=EINVAL;}
    if(error&&owned_runtime)*gcrt::guest_errno()=error;
    if(R64(RCX))fgo_lift_memory_write(s,R64(RCX),8,result);R64(RAX)=(u32)error;
}
static void portable_sopen_dispatch(GT *t,cpu_t *s){
    char path[4096];int fd=-1,error=EINVAL;
    /* import_call already popped the return address: caller stack arguments
       five/six are at +0x20/+0x28, unlike a generated function entry. */
    u64 out=M64(R64(RSP)+0x20);int secure=(int)M32(R64(RSP)+0x28);
    if(out&&portable_file_string(s,R64(RCX),path,sizeof path)){
        {std::lock_guard<std::mutex> lock(portable_boot->file_guard);
            error=fgo_boot_files_fd_open(portable_boot->desc.files,path,(int)R32(RDX),(int)R32(R8_),(int)R32(R9_),secure,&fd);}
    }else if(out)error=errno;
    blogf("FILES rooted CRT marker open ret=%llx out=%llx flags=%x share=%x mode=%x secure=%d fd=%d result=%d",rva_or(t->cur_ret),out,R32(RDX),R32(R8_),R32(R9_),secure,fd,error);
    if(out)fgo_lift_memory_write(s,out,4,(u32)fd);R64(RAX)=(u32)error;
}
static void portable_fd_close(GT *,cpu_t *s){
    int result;{std::lock_guard<std::mutex> lock(portable_boot->file_guard);result=fgo_boot_files_fd_close(portable_boot->desc.files,(int)R32(RCX));}
    R64(RAX)=(u32)result;
}
static void portable_fclose(GT *,cpu_t *s) {
    if(owned_runtime&&gstdio::is_stream((void*)R64(RCX))){std::lock_guard<std::mutex> lock(portable_boot->file_guard);R64(RAX)=(u32)gstdio::fclose((void*)R64(RCX));return;}
    int r=-1;{std::lock_guard<std::mutex> lock(portable_boot->file_guard);auto f=fgo_boot_files_lookup_native_file(portable_boot->desc.files,(void*)R64(RCX));
        if(f){r=fgo_boot_files_close(f);
            /* A stream opened through std::_Fiopen was handed over to the image's own
               file buffer. Its fclose call, made by translated code, is the closure:
               close the stream here and tell the backend, so nothing stays unresolved. */
            if(r&&errno==EBUSY){r=fclose((FILE*)R64(RCX));if(fgo_boot_files_native_closed(f))r=-1;}}}
    R64(RAX)=(u32)r;
}
static void portable_fread(GT *,cpu_t *s) {
    if(owned_runtime&&gstdio::is_stream((void*)R64(R9_))){R64(RAX)=gstdio::fread((void*)R64(RCX),(size_t)R64(RDX),(size_t)R64(R8_),(void*)R64(R9_));
        if(owned_file_trace())blogf("portable.owned_file fread stream=%llx size=%llu count=%llu -> %llu",R64(R9_),R64(RDX),R64(R8_),R64(RAX));return;}
    const u64 address=R64(RCX),size=R64(RDX),count=R64(R8_),handle=R64(R9_);u64 bytes=0,done=0;unsigned char data[65536];
    if(!portable_file_span(address,size,count,&bytes)||!bytes){R64(RAX)=0;return;}
    while(done<bytes){uint64_t amount=bytes-done>sizeof data?sizeof data:bytes-done,read=0;
        {std::lock_guard<std::mutex> lock(portable_boot->file_guard);auto f=fgo_boot_files_lookup_native_file(portable_boot->desc.files,(void*)handle);if(f)read=fgo_boot_files_read(f,data,1,amount);}
        if(read)portable_file_copy_out(s,address+done,data,read);done+=read;if(read!=amount)break;
    }R64(RAX)=done/size;
}
static void portable_fwrite(GT *,cpu_t *s) {
    if(owned_runtime&&gstdio::is_stream((void*)R64(R9_))){R64(RAX)=gstdio::fwrite((const void*)R64(RCX),(size_t)R64(RDX),(size_t)R64(R8_),(void*)R64(R9_));return;}
    const u64 address=R64(RCX),size=R64(RDX),count=R64(R8_),handle=R64(R9_);u64 bytes=0,done=0;unsigned char data[65536];
    if(!portable_file_span(address,size,count,&bytes)||!bytes){R64(RAX)=0;return;}
    while(done<bytes){uint64_t amount=bytes-done>sizeof data?sizeof data:bytes-done,written=0;
        for(uint64_t i=0;i<amount;++i)data[i]=(unsigned char)fgo_lift_memory_read(s,address+done+i,1);
        {std::lock_guard<std::mutex> lock(portable_boot->file_guard);auto f=fgo_boot_files_lookup_native_file(portable_boot->desc.files,(void*)handle);if(f)written=fgo_boot_files_write(f,data,1,amount);}
        done+=written;if(written!=amount)break;
    }R64(RAX)=done/size;
}
static void portable_fseek(GT *,cpu_t *s) { if(owned_runtime&&gstdio::is_stream((void*)R64(RCX))){R64(RAX)=(u32)gstdio::fseek((void*)R64(RCX),(i32)R32(RDX),(int)R32(R8_));return;} int r=-1;{std::lock_guard<std::mutex> lock(portable_boot->file_guard);auto f=fgo_boot_files_lookup_native_file(portable_boot->desc.files,(void*)R64(RCX));if(f)r=fgo_boot_files_seek(f,(i32)R32(RDX),R32(R8_));}R64(RAX)=(u32)r; }
static void portable_fseeki64(GT *,cpu_t *s) { if(owned_runtime&&gstdio::is_stream((void*)R64(RCX))){R64(RAX)=(u32)gstdio::fseek((void*)R64(RCX),(i64)R64(RDX),(int)R32(R8_));return;} int r=-1;{std::lock_guard<std::mutex> lock(portable_boot->file_guard);auto f=fgo_boot_files_lookup_native_file(portable_boot->desc.files,(void*)R64(RCX));if(f)r=fgo_boot_files_seek(f,(i64)R64(RDX),R32(R8_));}R64(RAX)=(u32)r; }
static void portable_ftell(GT *,cpu_t *s) { if(owned_runtime&&gstdio::is_stream((void*)R64(RCX))){const long long v=gstdio::ftell((void*)R64(RCX));R64(RAX)=v>0x7fffffffLL||v<0?(u64)(u32)-1:(u64)(u32)v;return;} u64 r=~0ULL;{std::lock_guard<std::mutex> lock(portable_boot->file_guard);auto f=fgo_boot_files_lookup_native_file(portable_boot->desc.files,(void*)R64(RCX));if(f)r=(u64)fgo_boot_files_tell(f);}R64(RAX)=r; }
static void portable_fiopen(GT *t,cpu_t *s) {
    static const struct {int mode;const char *text;} modes[]={{1,"r"},{2,"w"},{18,"w"},{10,"a"},{8,"a"},{3,"r+"},{19,"w+"},{11,"a+"},{9,"a+"}};
    int mode=(int)R32(RDX);const char *text=nullptr;
    for(auto &m:modes) if(m.mode==(mode&~(4|32|64|128)))text=m.text;
    char path[4096];u64 result=0;
    if(text&&portable_file_string(s,R64(RCX),path,sizeof path)){
        char full[8];snprintf(full,sizeof full,"%s%s",text,(mode&32)?"b":"");
        {std::lock_guard<std::mutex> lock(portable_boot->file_guard);
         if(owned_runtime){result=owned_fopen(path,full);if(result&&(mode&4)&&gstdio::fseek((void*)result,0,2)){gstdio::fclose((void*)result);result=0;}if(!result)guest_errno_from_host();}
         else{auto file=fgo_boot_files_open(portable_boot->desc.files,path,full);
            if(file&&(mode&4)&&fgo_boot_files_seek(file,0,2)){fgo_boot_files_close(file);file=nullptr;}
            result=(u64)(file?fgo_boot_files_transfer_native_file(file):nullptr);}}
        fs_log(t,"fstream open",path,result?FS_RO:FS_DENIED,result?"native FILE ownership transferred":"failed");
    }else if(!text)errno=EINVAL;R64(RAX)=result;
}
static void portable_current_dir(GT *,cpu_t *s) {
    unsigned char data[16384];uint64_t n=0,capacity=R32(RCX);int r=-1;
    if(capacity>INT_MAX){errno=EINVAL;R64(RAX)=0;return;}
    {std::lock_guard<std::mutex> lock(portable_boot->file_guard);r=fgo_boot_files_app_directory(portable_boot->desc.files,R64(RDX)?(char*)data:nullptr,capacity>sizeof data?sizeof data:capacity,&n);}
    if(!r)portable_file_copy_out(s,R64(RDX),data,n);R64(RAX)=r?(u32)n:(u32)(n-1);
}
static void portable_find_first(GT *,cpu_t *s){
    char pattern[4096];unsigned char data[FGO_BOOT_FINDDATA64_BYTES];u64 result=FGO_BOOT_FIND_INVALID;
    if(portable_file_string(s,R64(RCX),pattern,sizeof pattern)&&R64(RDX)){
        {std::lock_guard<std::mutex> lock(portable_boot->file_guard);result=fgo_boot_file_find_first(portable_boot->file_bridge,pattern,data,sizeof data);}
        if(result!=FGO_BOOT_FIND_INVALID)portable_file_copy_out(s,R64(RDX),data,sizeof data);
    }else if(!R64(RDX))errno=EINVAL;R64(RAX)=result;
}
static void portable_find_next(GT *,cpu_t *s){
    unsigned char data[FGO_BOOT_FINDDATA64_BYTES];int result=-1;
    if(R64(RDX)){std::lock_guard<std::mutex> lock(portable_boot->file_guard);result=fgo_boot_file_find_next(portable_boot->file_bridge,R64(RCX),data,sizeof data);}else errno=EINVAL;
    if(!result)portable_file_copy_out(s,R64(RDX),data,sizeof data);R64(RAX)=(u32)result;
}
static void portable_find_close(GT *,cpu_t *s){int result;{std::lock_guard<std::mutex> lock(portable_boot->file_guard);result=fgo_boot_file_find_close(portable_boot->file_bridge,R64(RCX));}R64(RAX)=(u32)result;}
