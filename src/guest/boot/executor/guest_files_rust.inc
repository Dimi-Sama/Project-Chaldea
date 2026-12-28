/* The image's file calls in Rust (guest_files.h). Included by whole_boot.cpp instead of guest_files.inc. */
#include "guest_files.h"
static bool owned_file_trace(){static const bool on=[]{const char *v=getenv("FGO_TRACE_OWNED_FILES");return v&&!strcmp(v,"1");}();return on;}
template<unsigned Call> static void file_call(GT *t,cpu_t *s){
    const fgo_guest_files_host host={portable_boot->desc.files,portable_boot->file_bridge,
        [](void *m,uint32_t take){if(take)((std::mutex*)m)->lock();else ((std::mutex*)m)->unlock();},&portable_boot->file_guard,
        [](void *thread,const char *text){blogf("%s (from %llx)",text,rva_or(((GT*)thread)->cur_ret));},
        [](void *thread,const char *operation,const char *path,uint32_t found){fs_log((GT*)thread,operation,path,found||!strcmp(operation,"stat")?FS_RO:FS_DENIED,found?"found":"failed");},
        [](uint32_t error){SetLastError(error);},owned_runtime?1u:0u,owned_file_trace()?1u:0u};
    if(!fgo_guest_files_call(Call,s,t,&host))portable_unavailable(t,s);
}
static constexpr adapter portable_stat=file_call<FGO_GUEST_FILE_STAT>,portable_mkdir=file_call<FGO_GUEST_FILE_MKDIR>,
    portable_remove=file_call<FGO_GUEST_FILE_REMOVE>,portable_rmdir=file_call<FGO_GUEST_FILE_RMDIR>,
    portable_rename=file_call<FGO_GUEST_FILE_RENAME>,portable_move_file_ex_a=file_call<FGO_GUEST_FILE_MOVE>,
    portable_fopen=file_call<FGO_GUEST_FILE_FOPEN>,portable_fopen_s=file_call<FGO_GUEST_FILE_FOPEN_S>,
    portable_fiopen=file_call<FGO_GUEST_FILE_FIOPEN>,portable_sopen_dispatch=file_call<FGO_GUEST_FILE_SOPEN>,
    portable_fd_close=file_call<FGO_GUEST_FILE_CLOSE>,portable_fclose=file_call<FGO_GUEST_FILE_FCLOSE>,
    portable_fread=file_call<FGO_GUEST_FILE_FREAD>,portable_fwrite=file_call<FGO_GUEST_FILE_FWRITE>,
    portable_fseek=file_call<FGO_GUEST_FILE_FSEEK>,portable_fseeki64=file_call<FGO_GUEST_FILE_FSEEKI64>,
    portable_ftell=file_call<FGO_GUEST_FILE_FTELL>,portable_current_dir=file_call<FGO_GUEST_FILE_DIRECTORY>,
    portable_find_first=file_call<FGO_GUEST_FILE_FIND_FIRST>,portable_find_next=file_call<FGO_GUEST_FILE_FIND_NEXT>,
    portable_find_close=file_call<FGO_GUEST_FILE_FIND_CLOSE>;
