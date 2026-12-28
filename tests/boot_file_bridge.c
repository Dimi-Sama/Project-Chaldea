#include "file_bridge.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <direct.h>
#include <sys/stat.h>
#include <io.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"C06 bridge check line %d failed: %s errno=%d\n",__LINE__,#x,errno);return 1;}checks++; } while(0)
int main(int argc,char **argv) {
    if(argc!=2){fprintf(stderr,"usage: boot_file_bridge_tests absolute-owned-test-base\n");return 2;}
    uint32_t checks=0;unsigned char output[320],untouched[320];memset(untouched,0xa5,sizeof untouched);
    fgo_boot_file_info s={0};s.device=0x12345678;s.remote_device=0x87654321;s.inode=0xabcd;s.mode=0x8124;
    s.links=-2;s.user=3;s.group=-4;s.bytes=0x123456789;s.accessed_seconds=-1;s.modified_seconds=2;s.created_seconds=0xabcdef01;
    struct _stat64 native={0};native.st_dev=s.device;native.st_rdev=s.remote_device;native.st_ino=(unsigned short)s.inode;native.st_mode=(unsigned short)s.mode;
    native.st_nlink=(short)s.links;native.st_uid=(short)s.user;native.st_gid=(short)s.group;native.st_size=s.bytes;native.st_atime=s.accessed_seconds;native.st_mtime=s.modified_seconds;native.st_ctime=s.created_seconds;
    memcpy(output,untouched,sizeof output);CHECK(!fgo_boot_file_stat64_write(&s,output,sizeof output));
    CHECK(!memcmp(output,&native,sizeof native));CHECK(!memcmp(output+56,untouched+56,sizeof output-56));
    memcpy(output,untouched,sizeof output);CHECK(fgo_boot_file_stat64_write(&s,output,55)==-1 && errno==EINVAL);CHECK(!memcmp(output,untouched,sizeof output));
    s.inode=65536;CHECK(fgo_boot_file_stat64_write(&s,output,sizeof output)==-1 && errno==EOVERFLOW);CHECK(!memcmp(output,untouched,sizeof output));s.inode=0;
    s.bytes=UINT64_C(1)<<63;CHECK(fgo_boot_file_stat64_write(&s,output,sizeof output)==-1 && errno==EOVERFLOW);s.bytes=0;s.links=32768;
    CHECK(fgo_boot_file_stat64_write(&s,output,sizeof output)==-1 && errno==EOVERFLOW);
    fgo_boot_file_entry entry={0};strcpy(entry.name,"owned.bin");entry.attributes=0x20;entry.bytes=0x1020304;entry.created_seconds=-1;entry.accessed_seconds=3;entry.modified_seconds=4;
    struct __finddata64_t find={0};find.attrib=entry.attributes;find.size=entry.bytes;find.time_create=entry.created_seconds;find.time_access=entry.accessed_seconds;find.time_write=entry.modified_seconds;strcpy(find.name,entry.name);
    memcpy(output,untouched,sizeof output);CHECK(!fgo_boot_file_find64_write(&entry,output,sizeof output));CHECK(!memcmp(output,&find,sizeof find));CHECK(!memcmp(output+304,untouched+304,sizeof output-304));
    memcpy(output,untouched,sizeof output);CHECK(fgo_boot_file_find64_write(&entry,output,303)==-1 && errno==EINVAL);CHECK(!memcmp(output,untouched,sizeof output));
    memset(entry.name,'a',260);entry.name[260]=0;CHECK(fgo_boot_file_find64_write(&entry,output,sizeof output)==-1 && errno==ENAMETOOLONG);CHECK(!memcmp(output,untouched,sizeof output));
    entry.name[0]=(char)0xc3;entry.name[1]=0;CHECK(fgo_boot_file_find64_write(&entry,output,sizeof output)==-1 && errno==EILSEQ);CHECK(!memcmp(output,untouched,sizeof output));
    memset(entry.name,'a',sizeof entry.name);CHECK(fgo_boot_file_find64_write(&entry,output,sizeof output)==-1 && errno==EINVAL);CHECK(!memcmp(output,untouched,sizeof output));
    memset(entry.name,0,sizeof entry.name);entry.bytes=UINT64_C(1)<<63;CHECK(fgo_boot_file_find64_write(&entry,output,sizeof output)==-1 && errno==EOVERFLOW);
    char base[4096],roots[4][4096],file[4096];CHECK(strlen(argv[1])<3000 && argv[1][1]==':');
    snprintf(base,sizeof base,"%s/bridge-%lu-%llu",argv[1],GetCurrentProcessId(),(unsigned long long)GetTickCount64());
    if(_mkdir(argv[1]))CHECK(errno==EEXIST);CHECK(!_mkdir(base));const char *names[]={"data","state","cache","log"};
    for(unsigned i=0;i<4;i++){snprintf(roots[i],sizeof roots[i],"%s/%s",base,names[i]);CHECK(!_mkdir(roots[i]));}
    snprintf(file,sizeof file,"%s/owned.bin",roots[0]);FILE *fixture=fopen(file,"wb");CHECK(fixture!=NULL);CHECK(fwrite("owned",1,5,fixture)==5);CHECK(!fclose(fixture));
    fgo_boot_files_desc desc={roots[0],roots[1],roots[2],roots[3],roots[0]};fgo_boot_files *files=NULL;CHECK(fgo_boot_files_create(&desc,&files)==FGO_OK);
    CHECK(!fgo_boot_file_stat64(files,"owned.bin",output,sizeof output));struct _stat64 actual={0};memcpy(&actual,output,sizeof actual);
    CHECK(!_stat64(file,&native));CHECK(actual.st_size==native.st_size && actual.st_mode==native.st_mode && actual.st_dev==native.st_dev && actual.st_mtime==native.st_mtime);
    memcpy(output,untouched,sizeof output);CHECK(fgo_boot_file_stat64(files,"missing",output,sizeof output)==-1 && errno==ENOENT);CHECK(!memcmp(output,untouched,sizeof output));
    fgo_boot_file_bridge *bridge=NULL;CHECK(!fgo_boot_file_bridge_create(files,&bridge));
    CHECK(!fgo_boot_files_mkdir(files,"Y:/"));CHECK(!fgo_boot_files_mkdir(files,"Y:/owned"));
    const char *paths[]={"Y:/owned/a.bin","Y:/owned/b.bin"};
    for(unsigned i=0;i<2;i++){fgo_boot_file *f=fgo_boot_files_open(files,paths[i],"wb");CHECK(f!=NULL);CHECK(fgo_boot_files_write(f,"owned",1,5)==5);CHECK(!fgo_boot_files_close(f));}
    uint64_t token=fgo_boot_file_find_first(bridge,"Y:/owned/*.bin",output,sizeof output);CHECK(token!=FGO_BOOT_FIND_INVALID && token>0);memcpy(&find,output,sizeof find);CHECK(find.size==5 && (!strcmp(find.name,"a.bin") || !strcmp(find.name,"b.bin")));
    CHECK(!fgo_boot_file_find_next(bridge,token,output,sizeof output));memcpy(&find,output,sizeof find);CHECK(find.size==5);
    memcpy(output,untouched,sizeof output);CHECK(fgo_boot_file_find_next(bridge,token,output,sizeof output)==-1 && errno==ENOENT);CHECK(!memcmp(output,untouched,sizeof output));
    CHECK(!fgo_boot_file_find_close(bridge,token));CHECK(fgo_boot_file_find_close(bridge,token)==-1 && errno==EBADF);
    CHECK(fgo_boot_file_find_next(bridge,UINT64_MAX-1,output,sizeof output)==-1 && errno==EBADF);
    CHECK(fgo_boot_file_find_first(bridge,"Y:/owned/no-match-*.bin",output,sizeof output)==FGO_BOOT_FIND_INVALID && errno==ENOENT);CHECK(!memcmp(output,untouched,sizeof output));
    token=fgo_boot_file_find_first(bridge,"Y:/owned/*.bin",output,sizeof output);CHECK(token!=FGO_BOOT_FIND_INVALID);CHECK(!fgo_boot_file_bridge_destroy(bridge));
    /* Actual native close has explicit notification; unresolved transfer retains ownership. */
    fgo_boot_file *f=fgo_boot_files_open(files,"owned.bin","rb");CHECK(f!=NULL);void *pointer=fgo_boot_files_transfer_native_file(f);CHECK(pointer!=NULL);
    CHECK(fgo_boot_files_destroy(files)==-1 && errno==EBUSY);CHECK(!fclose((FILE *)pointer));CHECK(!fgo_boot_files_native_closed(f));CHECK(!fgo_boot_files_destroy(files));
    printf("PASS: C06 guest file record bridge (%u owned checks): x64 widths/padding, overflow/capacity, enumeration identity/errors, native closure retention\n",checks);return 0;
}
