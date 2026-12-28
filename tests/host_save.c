#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "host.h"
#include "local_profile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#ifdef _WIN32
#include <process.h>
#define task_pid _getpid
#else
#include <unistd.h>
#include <sys/stat.h>
#define task_pid getpid
#endif
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr,"host_save check %u line %d: %s\n",checks,__LINE__,#x); return 1; } } while(0)
typedef struct { char base[FGO_HOST_PATH_CAPACITY]; } store;
static fgo_status read_record(void *u,const char *key,void *out,uint64_t cap,uint64_t *n) {
    char path[FGO_HOST_PATH_CAPACITY]; snprintf(path,sizeof path,"%s/%s",((store*)u)->base,key);
    return fgo_host_save_read(path,out,cap,n);
}
static fgo_status write_record(void *u,const char *key,const void *data,uint64_t n) {
    char path[FGO_HOST_PATH_CAPACITY]; snprintf(path,sizeof path,"%s/%s",((store*)u)->base,key);
    return fgo_host_save_replace(path,data,n);
}
static uint64_t entropy(void *u) { (void)u; return UINT64_C(0x123456789abcdef0); }
int main(int argc,char **argv) {
    unsigned checks=0; char base[FGO_HOST_PATH_CAPACITY], root[FGO_HOST_PATH_CAPACITY], path[FGO_HOST_PATH_CAPACITY], other[FGO_HOST_PATH_CAPACITY];
    char out[32]; uint64_t count=77; fgo_host_io_error error;
    if(argc!=2) { fprintf(stderr,"usage: host_save_tests <absolute unique scratch directory>\n"); return 2; }
    CHECK(fgo_host_root(argv[1],base)==FGO_OK);
    snprintf(root,sizeof root,"%s/host-save-%d/profiles with spaces-\xe6\x97\xa5\xe6\x9c\xac",base,(int)task_pid());
    /* Absent suffixes must retain their spelling. */
    CHECK(fgo_host_root(root,other)==FGO_OK && !strcmp(root,other));
    CHECK(fgo_host_directory(root,1)==FGO_OK);
    snprintf(path,sizeof path,"%s/nested/save.bin",root);
    memset(out,0x5a,sizeof out);
    CHECK(fgo_host_save_read(path,out,sizeof out,&count)==FGO_UNAVAILABLE && count==77 && out[0]==0x5a);
    CHECK(fgo_host_save_replace(path,"first payload",13)==FGO_OK);
    CHECK(fgo_host_save_read(path,out,sizeof out,&count)==FGO_OK && count==13 && !memcmp(out,"first payload",13));
    CHECK(fgo_host_save_replace(path,"new",3)==FGO_OK);
    CHECK(fgo_host_save_read(path,out,sizeof out,&count)==FGO_OK && count==3 && !memcmp(out,"new",3));
    CHECK(fgo_host_save_replace(path,"x",FGO_HOST_FILE_LIMIT+1u)==FGO_INVALID);
    count=77; CHECK(fgo_host_save_read(path,out,2,&count)==FGO_INVALID && count==77);
    CHECK(fgo_host_save_read(path,out,sizeof out,&count)==FGO_OK && count==3 && !memcmp(out,"new",3));
    CHECK(fgo_host_save_replace(path,NULL,0)==FGO_OK);
    CHECK(fgo_host_save_read(path,out,sizeof out,&count)==FGO_OK && count==0);
    /* A non-directory ancestor must be an explicit failure, never an absent profile. */
    snprintf(other,sizeof other,"%s/child/save.bin",path);
    CHECK(fgo_host_save_replace(other,"bad",3)!=FGO_OK);
    CHECK(fgo_host_save_read(other,out,sizeof out,&count)==FGO_INVALID);
    /* Diagnostics belong to the immediately preceding host operation; a later successful one clears them. */
    fgo_host_io_error_get(&error);
#ifndef _WIN32
    CHECK(error.status==FGO_INVALID && error.native_error==ENOTDIR && !strcmp(error.operation,"require-directory") && error.path[0]=='/');
#endif
    CHECK(fgo_host_root(root,other)==FGO_OK && !strcmp(root,other));
    fgo_host_io_error_get(&error);
    CHECK(error.status==FGO_OK && !error.native_error && !error.exists && !error.readable && !error.writable && !error.operation[0] && !error.path[0]);
#ifndef _WIN32
    { char from_root[FGO_HOST_PATH_CAPACITY]; snprintf(from_root,sizeof from_root,"/fgo-absent-root-%d/deeper/leaf",(int)task_pid());
      CHECK(fgo_host_root(from_root,other)==FGO_OK && !strcmp(from_root,other)); } /* read only; no root-level creation */
    { struct stat st; CHECK(stat(path,&st)==0 && (st.st_mode&0777)==0600); }
    snprintf(other,sizeof other,"%s/link.bin",root);
    CHECK(symlink(path,other)==0);
    CHECK(fgo_host_save_replace(other,"bad",3)==FGO_INVALID);
    CHECK(fgo_host_save_read(other,out,sizeof out,&count)==FGO_INVALID);
    fgo_host_io_error_get(&error); CHECK(error.native_error==ELOOP && !strcmp(error.operation,"refuse-link"));
    CHECK(unlink(other)==0);
    snprintf(other,sizeof other,"%s/link-dir",root); CHECK(symlink(root,other)==0);
    { char canonical[FGO_HOST_PATH_CAPACITY]; CHECK(fgo_host_root(other,canonical)==FGO_OK && !strcmp(canonical,root)); }
    { char linked[FGO_HOST_PATH_CAPACITY]; snprintf(linked,sizeof linked,"%s/no-save",other);
      CHECK(fgo_host_save_replace(linked,"bad",3)==FGO_INVALID); }
    CHECK(unlink(other)==0);
    if(geteuid()!=0) {
        CHECK(chmod(path,0000)==0);
        fgo_status read_status=fgo_host_save_read(path,out,sizeof out,&count); fgo_host_io_error_get(&error);
        int read_restored=chmod(path,0600)==0;
        CHECK(read_restored && read_status==FGO_IO_ERROR && error.native_error==EACCES && !strcmp(error.operation,"open"));
        snprintf(other,sizeof other,"%s/readonly",root); CHECK(fgo_host_directory(other,1)==FGO_OK && chmod(other,0500)==0);
        char denied[FGO_HOST_PATH_CAPACITY]; snprintf(denied,sizeof denied,"%s/save.bin",other);
        fgo_status s=fgo_host_save_replace(denied,"bad",3); fgo_host_io_error_get(&error);
        int restored=chmod(other,0700)==0;
        CHECK(restored && s==FGO_IO_ERROR && error.native_error==EACCES && !strcmp(error.operation,"open-temp"));
    }
#endif
    /* The exact production local-profile open path: create once, close, reopen without entropy.
       Owned fixture records only; this does not claim original-game registration. */
    { store local; snprintf(local.base,sizeof local.base,"%s/profile",root);
      fgo_local_profile_desc d={FGO_LOCAL_PROFILE_VERSION,{&local,read_record,write_record},entropy,NULL};
      fgo_local_profile *p=NULL; fgo_local_identity before,after;
      CHECK(fgo_local_profile_open(&d,&p)==FGO_OK);
      CHECK(fgo_local_profile_identity(p,&before)==FGO_OK && fgo_local_profile_close(p)==FGO_OK);
      d.entropy=NULL; p=NULL; CHECK(fgo_local_profile_open(&d,&p)==FGO_OK);
      CHECK(fgo_local_profile_identity(p,&after)==FGO_OK && before.profile_id==after.profile_id && !memcmp(before.code,after.code,sizeof before.code));
      CHECK(fgo_local_profile_close(p)==FGO_OK); }
    printf("host_save: %u checks passed (owned scratch only)\n",checks);
    return 0;
}
