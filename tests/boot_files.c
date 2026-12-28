#include "boot_files.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <io.h>
#include <direct.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"C06 owned FS check line %d failed: %s errno=%d\n",__LINE__,#x,errno); return 1; } checks++; } while(0)
int main(int argc,char **argv) {
    if(argc!=2 && argc!=3) { fprintf(stderr,"usage: boot_files_tests absolute-owned-test-base [owned-reparse-root]\n"); return 2; }
    uint32_t checks=0; char base[4096],roots[4][4096],path[4096];
    CHECK(strlen(argv[1])<3000 && strlen(argv[1])>3 && argv[1][1]==':');
    snprintf(base,sizeof base,"%s/test-%lu-%llu",argv[1],GetCurrentProcessId(),(unsigned long long)GetTickCount64());
    if(_mkdir(argv[1])) CHECK(errno==EEXIST);
    CHECK(!_mkdir(base));
    const char *names[]={"data","state","cache","log"};
    for(unsigned i=0;i<4;i++) { snprintf(roots[i],sizeof roots[i],"%s/%s",base,names[i]); CHECK(!_mkdir(roots[i])); }
    snprintf(path,sizeof path,"%s/input.bin",roots[0]);
    FILE *owned=fopen(path,"wb"); CHECK(owned!=NULL); CHECK(fwrite("owned-data",1,10,owned)==10); CHECK(!fclose(owned));
    fgo_boot_files_desc d={roots[0],roots[1],roots[2],roots[3],roots[0]}; fgo_boot_files *fs=NULL;
    CHECK(fgo_boot_files_create(&d,&fs)==FGO_OK && fs);
    fgo_boot_file_info stat={0}; CHECK(!fgo_boot_files_stat(fs,"./input.bin",&stat) && stat.bytes==10);
    fgo_boot_file *f=fgo_boot_files_open(fs,"input.bin","rb"); CHECK(f!=NULL);
    void *native=fgo_boot_files_borrow_native_file(f); CHECK(native!=NULL && fgo_boot_files_lookup_native_file(fs,native)==f);
    char bytes[32]={0}; CHECK(fgo_boot_files_read(f,bytes,1,10)==10 && !memcmp(bytes,"owned-data",10));
    CHECK(!fgo_boot_files_seek(f,-4,2) && fgo_boot_files_tell(f)==6);
    CHECK(fgo_boot_files_write(f,"x",1,1)==0 && errno==EACCES);
    CHECK(!fgo_boot_files_close(f)); CHECK(fgo_boot_files_lookup_native_file(fs,native)==NULL && errno==EBADF);
    CHECK(fgo_boot_files_open(fs,"../input.bin","rb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"input.bin:secret","rb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"C:/elsewhere/input.bin","rb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"CON.txt","wb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"input.bin","r++")==NULL && errno==EINVAL);
    CHECK(fgo_boot_files_open(fs,"am/config.json","rb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"keys/cabinet.pem","rb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"identity/token","wb")==NULL && errno==EACCES);
    {   /* Screen-art containers pass the "aime" token by exact shape; the token denies everything else */
        char art_path[4096];
        static const char *const dirs[]={"rom","rom/aet","rom/sprite","rom/sound","rom/hw"};
        static const char *const art[]={"rom/sprite/spr_sel_aimeinfo.farc","rom/sprite/spr_sel_aimeinfo_table.bin","rom/aet/aet_sel_aimeinfo.farc","ROM\\Sprite\\SPR_SEL_AIMEINFO.FARC"};
        static const char *const refused[]={"rom/hw/aime/firmware.bin","rom/hw/aime","rom/sound/se_aime.farc","rom/sprite/aime.farc","rom/sprite/sel_aimeinfo.farc",
            "rom/sprite/spr_aime/spr_x.farc","rom/sprite/spr_sel_aimeinfo.ini","rom/sprite/spr_sel_aimeinfo.farc.bak","rom/sprite/spr_sel_aimeinfo_table.json",
            "rom/aet/aet_sel_aimeinfo_table.bin","rom/aet/aet_aime_keychip.farc","rom/aet/spr_sel_aimeinfo.farc","rom/aet/aet_sel aimeinfo.farc","rom/aet/aet_aime-info.farc",
            "aime/rom/sprite/spr_x.farc","rom/sprite2/spr_sel_aimeinfo.farc","Y:/rom/sprite/spr_sel_aimeinfo.farc","rom/aimeinfo.farc","aime.txt"};
        for(unsigned i=0;i<sizeof dirs/sizeof dirs[0];i++) { snprintf(art_path,sizeof art_path,"%s/%s",roots[0],dirs[i]); CHECK(!_mkdir(art_path)); }
        for(unsigned i=0;i<3;i++) { snprintf(art_path,sizeof art_path,"%s/%s",roots[0],art[i]); FILE *a=fopen(art_path,"wb"); CHECK(a!=NULL); CHECK(fwrite("art",1,3,a)==3); CHECK(!fclose(a)); }
        snprintf(art_path,sizeof art_path,"%s/rom/sound/se_aime.farc",roots[0]); { FILE *a=fopen(art_path,"wb"); CHECK(a!=NULL); CHECK(!fclose(a)); }
        for(unsigned i=0;i<sizeof art/sizeof art[0];i++) { fgo_boot_file *a=fgo_boot_files_open(fs,art[i],"rb"); CHECK(a!=NULL); CHECK(fgo_boot_files_read(a,bytes,1,3)==3 && !memcmp(bytes,"art",3)); CHECK(!fgo_boot_files_close(a)); }
        CHECK(!fgo_boot_files_stat(fs,"rom/aet/aet_sel_aimeinfo.farc",&stat) && stat.bytes==3);
        CHECK(fgo_boot_files_open(fs,"rom/sprite/spr_sel_aimeinfo.farc","wb")==NULL);              /* still a read-only root */
        for(unsigned i=0;i<sizeof refused/sizeof refused[0];i++) { errno=0; CHECK(fgo_boot_files_open(fs,refused[i],"rb")==NULL && errno==EACCES); }
        errno=0; CHECK(fgo_boot_files_stat(fs,"rom/sound/se_aime.farc",&stat)==-1 && errno==EACCES);
    }
    CHECK(fgo_boot_files_stat(fs,"missing.bin",&stat)==-1 && errno==ENOENT);
    CHECK(fgo_boot_files_stat(fs,"Y:/",&stat)==-1 && errno==ENOENT);
    CHECK(!fgo_boot_files_mkdir(fs,"Y:/")); CHECK(!fgo_boot_files_mkdir(fs,"Y:/SDEJ"));
    CHECK(!fgo_boot_files_mkdir(fs,"Y:/SDEJ/ram")); CHECK(!fgo_boot_files_mkdir(fs,"Y:/SDEJ/ram/tmp"));
    CHECK(fgo_boot_files_mkdir(fs,"Y:/not-a-parent/child")==-1 && errno==ENOENT);
    fgo_boot_file_entry e={0}; CHECK(fgo_boot_files_find_first(fs,"Y:/SDEJ/ram/tmp/*",&e)==NULL && errno==ENOENT);
    f=fgo_boot_files_open(fs,"Y:/SDEJ/ram/tmp/output.bin","wb"); CHECK(f!=NULL);
    CHECK(fgo_boot_files_write(f,"owned-output",1,12)==12); CHECK(!fgo_boot_files_flush(f)); CHECK(!fgo_boot_files_close(f));
    CHECK(!fgo_boot_files_stat(fs,"Y:/SDEJ/ram/tmp/output.bin",&stat) && stat.bytes==12);
    fgo_boot_find *list=fgo_boot_files_find_first(fs,"Y:/SDEJ/ram/tmp/*.bin",&e);
    CHECK(list && !strcmp(e.name,"output.bin") && e.bytes==12); CHECK(fgo_boot_files_find_next(list,&e)==-1 && errno==ENOENT); CHECK(!fgo_boot_files_find_close(list));
    CHECK(!fgo_boot_files_rename(fs,"Y:/SDEJ/ram/tmp/output.bin","Y:/SDEJ/ram/tmp/renamed.bin"));
    CHECK(!fgo_boot_files_remove(fs,"Y:/SDEJ/ram/tmp/renamed.bin"));
    CHECK(!fgo_boot_files_rmdir(fs,"Y:/SDEJ/ram/tmp"));
    CHECK(fgo_boot_files_rmdir(fs,".")==-1 && errno==EACCES);
    /* Copy-on-write update preserves actual DATA bytes and mirrors only owned data. */
    f=fgo_boot_files_open(fs,path,"r+b"); CHECK(f!=NULL); CHECK(fgo_boot_files_write(f,"X",1,1)==1); CHECK(!fgo_boot_files_close(f));
    f=fgo_boot_files_open(fs,"input.bin","rb"); CHECK(f!=NULL); CHECK(fgo_boot_files_read(f,bytes,1,1)==1 && bytes[0]=='X'); CHECK(!fgo_boot_files_close(f));
    owned=fopen(path,"rb"); CHECK(owned!=NULL); CHECK(fread(bytes,1,10,owned)==10 && !memcmp(bytes,"owned-data",10)); CHECK(!fclose(owned));
    CHECK(!fgo_boot_files_remove(fs,"input.bin"));
    /* Actual UCRT integer descriptor ownership is independent of FILE. The
       reached marker operation creates/truncates then closes, with no guest
       read/write/seek helper or CRT descriptor-structure emulation. */
    int raw=-1;
    CHECK(fgo_boot_files_fd_close(fs,0)==-1 && errno==EBADF);
    CHECK(fgo_boot_files_fd_open(fs,"../raw.bin",0x301,0x40,0x180,0,&raw)==EACCES && raw==-1);
    CHECK(fgo_boot_files_fd_open(fs,"config.json",0x301,0x40,0x180,0,&raw)==EACCES && raw==-1);
    CHECK(fgo_boot_files_fd_open(fs,"raw.bin",0x302,0x40,0x180,0,&raw)==ENOTSUP && raw==-1);
    CHECK(fgo_boot_files_fd_open(fs,"raw.bin",0x301,0x40,0x180,1,&raw)==ENOTSUP && raw==-1);
    CHECK(fgo_boot_files_fd_open(fs,"raw.bin",0x301,0x20,0x180,0,&raw)==ENOTSUP && raw==-1);
    CHECK(fgo_boot_files_fd_open(fs,"Y:/missing/marker.bin",0x301,0x40,0x180,0,&raw)==ENOENT && raw==-1);
    /* The start-parameter file the game generates for its cabinet service is ordinary and
       stays on the STATE drive: that one name is writable there, nowhere else, and no other
       service file becomes reachable through it. */
    f=fgo_boot_files_open(fs,"Y:/SDEJ/amdaemon_aux.json","wb");CHECK(f!=NULL);CHECK(fgo_boot_files_write(f,"{}",1,2)==2);CHECK(!fgo_boot_files_close(f));
    f=fgo_boot_files_open(fs,"Y:/SDEJ/amdaemon_aux.json","rb");CHECK(f!=NULL);CHECK(fgo_boot_files_read(f,bytes,1,2)==2&&bytes[0]=='{');CHECK(!fgo_boot_files_close(f));
    CHECK(fgo_boot_files_open(fs,"amdaemon_aux.json","wb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"SDEJ/amdaemon_aux.json","wb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"Y:/SDEJ/amdaemon_merge_result.json","wb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"Y:/SDEJ/amdaemon.exe.log","wb")==NULL && errno==EACCES);
    CHECK(fgo_boot_files_open(fs,"Y:/other/amdaemon_aux.json","wb")==NULL && errno==EACCES);
    CHECK(!fgo_boot_files_remove(fs,"Y:/SDEJ/amdaemon_aux.json"));
    f=fgo_boot_files_open(fs,"input.bin","rb");CHECK(f!=NULL);
    native=fgo_boot_files_borrow_native_file(f);CHECK(native!=NULL);
    CHECK(fgo_boot_files_fd_close(fs,_fileno((FILE*)native))==-1 && errno==EBADF);
    CHECK(fgo_boot_files_read(f,bytes,1,10)==10 && !memcmp(bytes,"owned-data",10));CHECK(!fgo_boot_files_close(f));
    CHECK(!fgo_boot_files_fd_open(fs,"Y:/SDEJ/ram/raw_marker.bin",0x301,0x40,0x180,0,&raw) && raw>=0);
    CHECK(!fgo_boot_files_fd_close(fs,raw));
    CHECK(fgo_boot_files_fd_close(fs,raw)==-1 && errno==EBADF);
    CHECK(!fgo_boot_files_stat(fs,"Y:/SDEJ/ram/raw_marker.bin",&stat) && !stat.bytes);
    /* Truncating a DATA/App name writes only its STATE overlay. */
    CHECK(!fgo_boot_files_fd_open(fs,path,0x301,0x40,0x180,0,&raw));CHECK(!fgo_boot_files_fd_close(fs,raw));
    CHECK(!fgo_boot_files_stat(fs,"input.bin",&stat) && !stat.bytes);
    owned=fopen(path,"rb");CHECK(owned!=NULL);CHECK(fread(bytes,1,10,owned)==10 && !memcmp(bytes,"owned-data",10));CHECK(!fclose(owned));
    CHECK(!fgo_boot_files_remove(fs,"input.bin"));
    /* Same-CRT FILE ownership transferred, native close explicitly acknowledged. */
    f=fgo_boot_files_open(fs,"input.bin","rb"); CHECK(f!=NULL);
    native=fgo_boot_files_transfer_native_file(f); CHECK(native!=NULL);
    CHECK(fgo_boot_files_destroy(fs)==-1 && errno==EBUSY);
    CHECK(fgo_boot_files_close(f)==-1 && errno==EBUSY);
    CHECK(!fclose((FILE *)native)); CHECK(!fgo_boot_files_native_closed(f));
    char cwd[4096]; uint64_t needed=0; CHECK(!fgo_boot_files_app_directory(fs,cwd,sizeof cwd,&needed) && needed>1);
    CHECK(fgo_boot_files_app_directory(fs,bytes,1,&needed)==-1 && errno==ERANGE);
    CHECK(!fgo_boot_files_fd_open(fs,"Y:/SDEJ/ram/raw_marker.bin",0x301,0x40,0x180,0,&raw));
    HANDLE raw_native=(HANDLE)_get_osfhandle(raw);CHECK(raw_native!=INVALID_HANDLE_VALUE);
    CHECK(!fgo_boot_files_destroy(fs));
    BY_HANDLE_FILE_INFORMATION raw_information;
    CHECK(!GetFileInformationByHandle(raw_native,&raw_information) && GetLastError()==ERROR_INVALID_HANDLE);
    /* Root overlap and work/reference writable roots are refused before access. */
    d.state_root_utf8=roots[0]; CHECK(fgo_boot_files_create(&d,&fs)==FGO_INVALID && errno==EACCES);
    if(argc==3) { d.state_root_utf8=roots[1]; d.data_root_utf8=argv[2]; CHECK(fgo_boot_files_create(&d,&fs)==FGO_INVALID && errno==EACCES); }
    d.state_root_utf8=roots[1]; d.data_root_utf8=roots[0];
    {   /* Language root: a read of a regular file under rom/ that the pack has comes from the pack; everything else
           (other directories, files the pack lacks, directories, writes) keeps its root; the pack is never written. */
        char pack[4096],p[4096]; snprintf(pack,sizeof pack,"%s/pack",base); CHECK(!_mkdir(pack));
        const char *dirs[]={"rom","rom/text"}; for(unsigned i=0;i<2;i++) { snprintf(p,sizeof p,"%s/%s",roots[0],dirs[i]); if(_mkdir(p)) CHECK(errno==EEXIST); snprintf(p,sizeof p,"%s/%s",pack,dirs[i]); CHECK(!_mkdir(p)); }
        const char *files[][3]={{"data","rom/text/menu.txt","japanese"},{"pack","rom/text/menu.txt","english"},{"data","rom/text/only_data.txt","data-only"},
                                {"pack","rom/text/only_pack.txt","pack-only"},{"data","top.txt","data-top"},{"pack","top.txt","pack-top"}};
        for(unsigned i=0;i<6;i++) { snprintf(p,sizeof p,"%s/%s",!strcmp(files[i][0],"data")?roots[0]:pack,files[i][1]); FILE *w=fopen(p,"wb"); CHECK(w && fputs(files[i][2],w)>=0 && !fclose(w)); }
        d.language_root_utf8=pack; fgo_boot_files *lfs=NULL; CHECK(fgo_boot_files_create(&d,&lfs)==FGO_OK && lfs);
        const char *reads[][2]={{"rom/text/menu.txt","english"},{"ROM\\text\\menu.txt","english"},{"rom/text/only_data.txt","data-only"},{"rom/text/only_pack.txt","pack-only"},{"top.txt","data-top"}};
        for(unsigned i=0;i<5;i++) { char got[32]={0}; fgo_boot_file *r=fgo_boot_files_open(lfs,reads[i][0],"rb"); CHECK(r!=NULL);
            CHECK(fgo_boot_files_read(r,got,1,sizeof got-1)==strlen(reads[i][1]) && !strcmp(got,reads[i][1])); CHECK(!fgo_boot_files_close(r)); }
        uint32_t root=99; char rel[4096];
        CHECK(!fgo_boot_files_resolve(lfs,"rom/text",0,&root,rel,sizeof rel) && root==0);              /* a directory keeps DATA */
        CHECK(!fgo_boot_files_mkdir(lfs,"rom") && !fgo_boot_files_mkdir(lfs,"rom/text"));                 /* state directories, as the game would */
        CHECK(!fgo_boot_files_resolve(lfs,"rom/text/menu.txt",1,&root,rel,sizeof rel) && root==1);     /* a write goes to STATE */
        fgo_boot_file *w=fgo_boot_files_open(lfs,"rom/text/menu.txt","wb"); CHECK(w && fgo_boot_files_write(w,"x",1,1)==1 && !fgo_boot_files_close(w));
        snprintf(p,sizeof p,"%s/rom/text/menu.txt",pack); FILE *check=fopen(p,"rb"); char kept[16]={0}; CHECK(check && fread(kept,1,7,check)==7 && !fclose(check) && !strcmp(kept,"english"));
        CHECK(fgo_boot_files_open(lfs,"rom/text/../../am/config.json","rb")==NULL && errno==EACCES);
        CHECK(!fgo_boot_files_destroy(lfs));
        /* V0.2.6: keeping the game's own font, rom/font/ is never served from the pack (other rom/ files still are) */
        snprintf(p,sizeof p,"%s/rom/font",roots[0]); if(_mkdir(p)) CHECK(errno==EEXIST); snprintf(p,sizeof p,"%s/rom/font",pack); CHECK(!_mkdir(p));
        {const char *ff[][2]={{"data","game-font"},{"pack","pack-font"}};
         for(unsigned i=0;i<2;i++){snprintf(p,sizeof p,"%s/rom/font/f.ttf",!strcmp(ff[i][0],"data")?roots[0]:pack);FILE *fw=fopen(p,"wb");CHECK(fw&&fputs(ff[i][1],fw)>=0&&!fclose(fw));}}
        for(int keep=0;keep<2;++keep){d.language_keeps_game_font=(uint32_t)keep;lfs=NULL;CHECK(fgo_boot_files_create(&d,&lfs)==FGO_OK&&lfs);
            char got[32]={0};fgo_boot_file *r=fgo_boot_files_open(lfs,"rom/font/f.ttf","rb");CHECK(r&&fgo_boot_files_read(r,got,1,sizeof got-1)==9&&!fgo_boot_files_close(r));
            CHECK(!strcmp(got,keep?"game-font":"pack-font"));
            memset(got,0,sizeof got);r=fgo_boot_files_open(lfs,"rom/text/only_pack.txt","rb");CHECK(r&&fgo_boot_files_read(r,got,1,sizeof got-1)==9&&!fgo_boot_files_close(r));
            CHECK(!strcmp(got,"pack-only"));CHECK(!fgo_boot_files_destroy(lfs));}
        d.language_keeps_game_font=0;
        /* a file the pack was not made for in this game: the game's own is served, any case, whole names only */
        for(int keep=0;keep<2;++keep){char got[32]={0};d.language_kept_utf8=keep?"rom/text/menu\nROM/Font/F.ttf\nrom/text/only":NULL;lfs=NULL;CHECK(fgo_boot_files_create(&d,&lfs)==FGO_OK&&lfs);
            fgo_boot_file *r=fgo_boot_files_open(lfs,"rom\\font\\f.ttf","rb");CHECK(r&&fgo_boot_files_read(r,got,1,sizeof got-1)==9&&!fgo_boot_files_close(r));CHECK(!strcmp(got,keep?"game-font":"pack-font"));
            memset(got,0,sizeof got);r=fgo_boot_files_open(lfs,"rom/text/only_pack.txt","rb");CHECK(r&&fgo_boot_files_read(r,got,1,sizeof got-1)==9&&!fgo_boot_files_close(r));CHECK(!strcmp(got,"pack-only"));CHECK(!fgo_boot_files_destroy(lfs));}
        d.language_kept_utf8=NULL;
        snprintf(p,sizeof p,"%s/missing",base); d.language_root_utf8=p; CHECK(fgo_boot_files_create(&d,&lfs)==FGO_INVALID);
        d.language_root_utf8=roots[1]; CHECK(fgo_boot_files_create(&d,&lfs)==FGO_INVALID && errno==EACCES);   /* never a write root */
        d.language_root_utf8=NULL;
    }
    printf("PASS: C06 owned filesystem (%u checks): read-only DATA, owned Y/overlay writes, real errors, native ownership, no proprietary fixtures\n",checks);
    return 0;
}
