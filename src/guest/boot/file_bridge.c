#include "file_bridge.h"
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
_Static_assert(CHAR_BIT==8,"C06 byte serialization requires 8-bit bytes");
#ifdef _WIN32
#include <sys/stat.h>
#include <io.h>
/* Compile-time evidence prevents accidental x86 packing or another CRT ABI.
   This evidenced target uses the native default packing shown below. */
_Static_assert(sizeof(void *)==8 && CHAR_BIT==8,"C06 Windows x64 bridge only");
_Static_assert(sizeof(struct _stat64)==56,"_stat64 size");
_Static_assert(offsetof(struct _stat64,st_dev)==0 && sizeof(((struct _stat64 *)0)->st_dev)==4,"dev");
_Static_assert(offsetof(struct _stat64,st_ino)==4 && sizeof(((struct _stat64 *)0)->st_ino)==2,"ino");
_Static_assert(offsetof(struct _stat64,st_mode)==6 && sizeof(((struct _stat64 *)0)->st_mode)==2,"mode");
_Static_assert(offsetof(struct _stat64,st_nlink)==8 && sizeof(((struct _stat64 *)0)->st_nlink)==2,"nlink");
_Static_assert(offsetof(struct _stat64,st_uid)==10 && sizeof(((struct _stat64 *)0)->st_uid)==2,"uid");
_Static_assert(offsetof(struct _stat64,st_gid)==12 && sizeof(((struct _stat64 *)0)->st_gid)==2,"gid");
_Static_assert(offsetof(struct _stat64,st_rdev)==16 && sizeof(((struct _stat64 *)0)->st_rdev)==4,"rdev");
_Static_assert(offsetof(struct _stat64,st_size)==24 && sizeof(((struct _stat64 *)0)->st_size)==8,"size");
_Static_assert(offsetof(struct _stat64,st_atime)==32 && sizeof(((struct _stat64 *)0)->st_atime)==8,"atime");
_Static_assert(offsetof(struct _stat64,st_mtime)==40 && sizeof(((struct _stat64 *)0)->st_mtime)==8,"mtime");
_Static_assert(offsetof(struct _stat64,st_ctime)==48 && sizeof(((struct _stat64 *)0)->st_ctime)==8,"ctime");
_Static_assert(sizeof(struct __finddata64_t)==304,"__finddata64_t size");
_Static_assert(offsetof(struct __finddata64_t,attrib)==0 && sizeof(((struct __finddata64_t *)0)->attrib)==4,"find attrib");
_Static_assert(offsetof(struct __finddata64_t,time_create)==8 && sizeof(((struct __finddata64_t *)0)->time_create)==8,"find create");
_Static_assert(offsetof(struct __finddata64_t,time_access)==16 && sizeof(((struct __finddata64_t *)0)->time_access)==8,"find access");
_Static_assert(offsetof(struct __finddata64_t,time_write)==24 && sizeof(((struct __finddata64_t *)0)->time_write)==8,"find write");
_Static_assert(offsetof(struct __finddata64_t,size)==32 && sizeof(((struct __finddata64_t *)0)->size)==8,"find size");
_Static_assert(offsetof(struct __finddata64_t,name)==40 && sizeof(((struct __finddata64_t *)0)->name)==260,"find name");
#endif
static int fail(int code) { errno=code; return -1; }
static void little(unsigned char *to,uint64_t value,unsigned bytes) { for(unsigned i=0;i<bytes;i++) to[i]=(unsigned char)(value>>(8*i)); }
int fgo_boot_file_stat64_write(const fgo_boot_file_info *s,void *out,uint64_t cap) {
    if(!s || !out || cap<FGO_BOOT_STAT64_BYTES) return fail(EINVAL);
    if(s->bytes>INT64_MAX || s->inode>UINT16_MAX || s->mode>UINT16_MAX ||
       s->links<INT16_MIN || s->links>INT16_MAX || s->user<INT16_MIN || s->user>INT16_MAX ||
       s->group<INT16_MIN || s->group>INT16_MAX) return fail(EOVERFLOW);
    unsigned char data[FGO_BOOT_STAT64_BYTES]={0};
    little(data,s->device,4);little(data+4,s->inode,2);little(data+6,s->mode,2);
    little(data+8,(uint16_t)s->links,2);little(data+10,(uint16_t)s->user,2);little(data+12,(uint16_t)s->group,2);
    little(data+16,s->remote_device,4);little(data+24,s->bytes,8);
    little(data+32,(uint64_t)s->accessed_seconds,8);little(data+40,(uint64_t)s->modified_seconds,8);little(data+48,(uint64_t)s->created_seconds,8);
    memcpy(out,data,sizeof data);return 0;
}
int fgo_boot_file_find64_write(const fgo_boot_file_entry *s,void *out,uint64_t cap) {
    if(!s || !out || cap<FGO_BOOT_FINDDATA64_BYTES) return fail(EINVAL);
    if(s->bytes>INT64_MAX) return fail(EOVERFLOW);
    const char *end=memchr(s->name,0,sizeof s->name);if(!end) return fail(EINVAL);
    size_t length=(size_t)(end-s->name);if(length>=260) return fail(ENAMETOOLONG);
    for(size_t i=0;i<length;i++) if((unsigned char)s->name[i]>=128) return fail(EILSEQ);
    unsigned char data[FGO_BOOT_FINDDATA64_BYTES]={0};
    little(data,s->attributes,4);little(data+8,(uint64_t)s->created_seconds,8);
    little(data+16,(uint64_t)s->accessed_seconds,8);little(data+24,(uint64_t)s->modified_seconds,8);little(data+32,s->bytes,8);
    memcpy(data+40,s->name,length+1);memcpy(out,data,sizeof data);return 0;
}
int fgo_boot_file_stat64(fgo_boot_files *files,const char *guest,void *out,uint64_t cap) {
    if(!out || cap<FGO_BOOT_STAT64_BYTES) return fail(EINVAL);
    fgo_boot_file_info s;if(fgo_boot_files_stat(files,guest,&s))return -1;
    return fgo_boot_file_stat64_write(&s,out,cap);
}
typedef struct find_record { uint64_t id;fgo_boot_find *find;struct find_record *next; } find_record;
struct fgo_boot_file_bridge { fgo_boot_files *files;find_record *records;uint64_t next_id; };
int fgo_boot_file_bridge_create(fgo_boot_files *files,fgo_boot_file_bridge **out) {
    if(!files || !out)return fail(EINVAL);fgo_boot_file_bridge *c=calloc(1,sizeof *c);if(!c)return fail(ENOMEM);
    c->files=files;c->next_id=1;*out=c;return 0;
}
uint64_t fgo_boot_file_find_first(fgo_boot_file_bridge *c,const char *pattern,void *out,uint64_t cap) {
    if(!c || !out || cap<FGO_BOOT_FINDDATA64_BYTES){errno=EINVAL;return FGO_BOOT_FIND_INVALID;}
    if(c->next_id>INT64_MAX){errno=EOVERFLOW;return FGO_BOOT_FIND_INVALID;}
    find_record *r=calloc(1,sizeof *r);if(!r){errno=ENOMEM;return FGO_BOOT_FIND_INVALID;}
    fgo_boot_file_entry entry;r->find=fgo_boot_files_find_first(c->files,pattern,&entry);
    if(!r->find){free(r);return FGO_BOOT_FIND_INVALID;}
    if(fgo_boot_file_find64_write(&entry,out,cap)){int saved=errno;fgo_boot_files_find_close(r->find);free(r);errno=saved;return FGO_BOOT_FIND_INVALID;}
    r->id=c->next_id++;r->next=c->records;c->records=r;return r->id;
}
static find_record **record(fgo_boot_file_bridge *c,uint64_t id) {
    if(!c || !id || id==FGO_BOOT_FIND_INVALID){errno=EBADF;return NULL;}
    find_record **r=&c->records;while(*r && (*r)->id!=id)r=&(*r)->next;
    if(!*r){errno=EBADF;return NULL;}return r;
}
int fgo_boot_file_find_next(fgo_boot_file_bridge *c,uint64_t id,void *out,uint64_t cap) {
    find_record **r=record(c,id);if(!r)return -1;if(!out || cap<FGO_BOOT_FINDDATA64_BYTES)return fail(EINVAL);
    fgo_boot_file_entry entry;if(fgo_boot_files_find_next((*r)->find,&entry))return -1;
    return fgo_boot_file_find64_write(&entry,out,cap);
}
int fgo_boot_file_find_close(fgo_boot_file_bridge *c,uint64_t id) {
    find_record **at=record(c,id);if(!at)return -1;find_record *r=*at;*at=r->next;
    int result=fgo_boot_files_find_close(r->find);free(r);return result;
}
int fgo_boot_file_bridge_destroy(fgo_boot_file_bridge *c) {
    if(!c)return fail(EINVAL);int result=0,saved=0;
    while(c->records)if(fgo_boot_file_find_close(c,c->records->id)){result=-1;saved=errno;}
    if(result){errno=saved;return -1;}free(c);return 0;
}
