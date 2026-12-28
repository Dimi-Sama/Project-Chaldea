/* C06 narrow owned backend. Guest ABI marshalling stays in the BOOT profile. */
#include "boot_files.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <io.h>
#include <fcntl.h>
#include <share.h>
#include <direct.h>
#include <sys/stat.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "own_games.h"
enum { DATA=0,STATE=1,CACHE=2,LOG=3,LANG=4,LIMIT=4096 };
typedef struct raw_fd { int native; uint32_t uncertain; struct raw_fd *next; } raw_fd;
struct fgo_boot_files { wchar_t roots[5][LIMIT],alias[LIMIT]; uint32_t has_language,keep_font; char *kept; fgo_boot_file *files; fgo_boot_find *finds; raw_fd *raw_fds; };
struct fgo_boot_file { fgo_boot_files *owner; FILE *native; uint32_t writable,transferred; struct fgo_boot_file *next; };
struct fgo_boot_find { fgo_boot_files *owner; intptr_t native; uint32_t root; char directory[LIMIT]; struct _wfinddata64_t entry; struct fgo_boot_find *next; };
static int fail(int e) { errno=e; return -1; }
static int win_error(DWORD e) { return fail(e==ERROR_FILE_NOT_FOUND || e==ERROR_PATH_NOT_FOUND ? ENOENT : e==ERROR_ALREADY_EXISTS || e==ERROR_FILE_EXISTS ? EEXIST : e==ERROR_DISK_FULL ? ENOSPC : e==ERROR_NOT_ENOUGH_MEMORY ? ENOMEM:EACCES); }
static int utf16(const char *s,wchar_t *out) {
    if (!s || strlen(s)>=LIMIT || !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,out,LIMIT)) return fail(EINVAL);
    for(wchar_t *p=out;*p;p++) if(*p==L'/') *p=L'\\';
    return 0;
}
static int absolute(const char *s,wchar_t *out) {
    wchar_t w[LIMIT]; if(utf16(s,w)) return -1;
    if(wcslen(w)<3 || w[1]!=L':' || w[2]!=L'\\' || wcschr(w+2,L':')) return fail(EACCES);
    DWORD length=GetFullPathNameW(w,LIMIT,out,NULL); if(!length || length>=LIMIT) return fail(ENAMETOOLONG);
    size_t n=wcslen(out); while(n>3 && out[n-1]==L'\\') out[--n]=0;
    return 0;
}
static int within(const wchar_t *path,const wchar_t *root) {
    size_t n=wcslen(root); return wcslen(path)>=n && !_wcsnicmp(path,root,n) && (!path[n] || path[n]==L'\\');
}
static int guard(wchar_t *path,int absent) {
    size_t n=wcslen(path);
    for(size_t i=3;i<=n;i++) if(!path[i] || path[i]==L'\\') {
        wchar_t saved=path[i]; path[i]=0; DWORD a=GetFileAttributesW(path); DWORD e=GetLastError(); path[i]=saved;
        if(a==INVALID_FILE_ATTRIBUTES) {
            if(absent && i==n && (e==ERROR_FILE_NOT_FOUND || e==ERROR_PATH_NOT_FOUND)) return 0;
            return fail(e==ERROR_ACCESS_DENIED ? EACCES:ENOENT);
        }
        if(a&FILE_ATTRIBUTE_REPARSE_POINT) return fail(EACCES);
        if(i<n && !(a&FILE_ATTRIBUTE_DIRECTORY)) return fail(ENOTDIR);
    }
    return 0;
}
/* state_drive: the path is on the owned STATE drive (guest Y:). The one name excepted there
   from the service-file exclusion is the start-parameter file the game itself generates for
   its cabinet service (ordinary role/enable flags, read back only by the owned service). */
/* The token "aime" keeps card-reader and identity material out of reach. Sprite and aet resource containers are
   ordinary screen art addressed by set name, and one original set is named after the panel it draws
   (rom/sprite/spr_sel_aimeinfo.farc, spr_sel_aimeinfo_table.bin, rom/aet/aet_sel_aimeinfo.farc: the layout of the
   player-information panel, a project decision). For exactly these name shapes, directly inside the two asset
   directories, that one token does not deny; every other token still applies to them, and the token still denies
   everything else (rom/hw/aime, rom/sound/se_aime.farc, any other directory or suffix, the state drive).
   low is the normalised lower-case path between slashes, e.g. "/rom/sprite/spr_sel_aimeinfo.farc/". */
static int screen_art_container(const char *low) {
    const char *name,*prefix; size_t n,i;
    if(!strncmp(low,"/rom/aet/",9)) { name=low+9; prefix="aet_"; }
    else if(!strncmp(low,"/rom/sprite/",12)) { name=low+12; prefix="spr_"; }
    else return 0;
    n=strlen(name); if(n<2 || name[n-1]!='/') return 0;
    n--; if(n<10 || strncmp(name,prefix,4)) return 0;
    if(n>5 && !memcmp(name+n-5,".farc",5)) n-=5;
    else if(prefix[0]=='s' && n>10 && !memcmp(name+n-10,"_table.bin",10)) n-=10;
    else return 0;
    for(i=4;i<n;i++) if(!((name[i]>='a' && name[i]<='z') || (name[i]>='0' && name[i]<='9') || name[i]=='_')) return 0;
    return n>4;
}
/* state_drive 3: not a name of the game but where the player keeps a root. A player called Jaime has a folder of that name:
   there "aime" denies only when it stands by itself. */
static int own_word(const char *low,const char *word) {
    for(const char *p=low;(p=strstr(p,word));p++) if(!((p[-1]>='a' && p[-1]<='z') || (unsigned char)p[-1]>=128)) return 1; /* low starts with '/' */
    return 0;
}
static int normalized(const char *input,char *out,int state_drive) {
    if(!input || strlen(input)>=LIMIT) return fail(EINVAL);
    wchar_t check[LIMIT]; if(utf16(input,check)) return -1;
    size_t used=0; const char *p=input;
    while(*p) {
        while(*p=='/' || *p=='\\') p++;
        const char *s=p; while(*p && *p!='/' && *p!='\\') p++;
        size_t n=(size_t)(p-s); if(!n || (n==1 && s[0]=='.')) continue;
        if((n==2 && s[0]=='.' && s[1]=='.') || s[n-1]=='.' || s[n-1]==' ') return fail(EACCES);
        for(size_t i=0;i<n;i++) if((unsigned char)s[i]<32 || strchr(":*?<>\"|",s[i])) return fail(EACCES);
        if(used) out[used++]='/'; memcpy(out+used,s,n); used+=n;
    }
    out[used]=0;
    char low[LIMIT+3]; low[0]='/';
    for(size_t i=0;i<used;i++) low[i+1]=(char)((out[i]>='A' && out[i]<='Z') ? out[i]+32:out[i]);
    low[used+1]='/'; low[used+2]=0;
    static const char *const denied[]={"/am/","/amfs/","/device/",".pem/",".key/",".pfx/",".ini/","/config.json/","/system_config.json/","/fgo-launcher.json/","/deck.json/","aime","keychip","/icf","amdaemon","/credentials/","/identity/","/authentication/","/licensing/","/payment/","/.git/","/.aws/"};
    if(!(state_drive==1 && !strcmp(low,"/sdej/amdaemon_aux.json/")) && !(state_drive==2 && !strcmp(low,"/drive_y/sdej/amdaemon_aux.json/")))
    for(size_t i=0;i<sizeof denied/sizeof denied[0];i++) if(strstr(low,denied[i])) {
        /* state_drive 2 is the same relative path probed under the state root first (reads overlay state on data);
           the guest's Y: drive (1) never gets the exception. */
        if(state_drive!=1 && !strcmp(denied[i],"aime") && (state_drive==3 ? !own_word(low,"aime") : screen_art_container(low))) continue;
        return fail(EACCES);
    }
    /* Windows device names otherwise ignore the ordinary filesystem path. */
    p=out; while(*p) { const char *s=p; while(*p && *p!='/') p++; size_t n=(size_t)(p-s), stem=0; while(stem<n && s[stem]!='.') stem++;
        if((stem==3 && (!_strnicmp(s,"con",3) || !_strnicmp(s,"prn",3) || !_strnicmp(s,"aux",3) || !_strnicmp(s,"nul",3))) ||
           (stem==4 && (!_strnicmp(s,"com",3) || !_strnicmp(s,"lpt",3)) && s[3]>='0' && s[3]<='9')) return fail(EACCES);
        if(*p) p++;
    }
    return 0;
}
static int host(fgo_boot_files *f,uint32_t root,const char *relative,wchar_t *path,int absent) {
    if(!f || root>LANG || (root==LANG && !f->has_language)) return fail(EINVAL);
    char n[LIMIT]; wchar_t tail[LIMIT]; if(normalized(relative,n,root==STATE?2:0) || utf16(n,tail)) return -1;
    if(wcslen(f->roots[root])+wcslen(tail)+2>=LIMIT) return fail(ENAMETOOLONG);
    wcscpy(path,f->roots[root]); if(*tail) { wcscat(path,L"\\"); wcscat(path,tail); }
    return guard(path,absent);
}
fgo_status fgo_boot_files_create(const fgo_boot_files_desc *d,fgo_boot_files **out) {
    if(!d || !out) { errno=EINVAL; return FGO_INVALID; } *out=NULL;
    const char *r[]={d->data_root_utf8,d->state_root_utf8,d->cache_root_utf8,d->log_root_utf8};
    fgo_boot_files *f=calloc(1,sizeof *f); if(!f) return FGO_UNAVAILABLE;
    for(unsigned i=0;i<4;i++) {
        if(absolute(r[i],f->roots[i]) || guard(f->roots[i],0)) { free(f); return FGO_INVALID; }
        char safe[LIMIT]; if(normalized(r[i]+2,safe,3)) { free(f); return FGO_INVALID; }
        DWORD a=GetFileAttributesW(f->roots[i]); if(!(a&FILE_ATTRIBUTE_DIRECTORY)) { free(f); errno=ENOTDIR; return FGO_INVALID; }
        /* anywhere on a player's computer, but never in this project's own game directory */
        if(i && fgo_in_own_games(f->roots[i],"")) { free(f); errno=EACCES; return FGO_INVALID; }
        for(unsigned j=0;j<i;j++) if(within(f->roots[i],f->roots[j]) || within(f->roots[j],f->roots[i])) { free(f); errno=EACCES; return FGO_INVALID; }
    }
    if(fgo_in_own_games(f->roots[0],"/fgo-arcade/reference") || absolute(d->guest_app_root_utf8,f->alias)) { free(f); errno=EACCES; return FGO_INVALID; }
    if(d->language_root_utf8) {   /* read-only data like DATA: never the reference, never one of the write roots */
        if(absolute(d->language_root_utf8,f->roots[LANG]) || guard(f->roots[LANG],0)) { free(f); return FGO_INVALID; }
        DWORD a=GetFileAttributesW(f->roots[LANG]); if(a==INVALID_FILE_ATTRIBUTES || !(a&FILE_ATTRIBUTE_DIRECTORY)) { free(f); errno=ENOTDIR; return FGO_INVALID; }
        if(fgo_in_own_games(f->roots[LANG],"/fgo-arcade/reference")) { free(f); errno=EACCES; return FGO_INVALID; }
        for(unsigned j=STATE;j<=LOG;j++) if(within(f->roots[LANG],f->roots[j]) || within(f->roots[j],f->roots[LANG])) { free(f); errno=EACCES; return FGO_INVALID; }
        f->has_language=1;f->keep_font=d->language_keeps_game_font!=0;
        if(d->language_kept_utf8 && !(f->kept=strdup(d->language_kept_utf8))) { free(f); return FGO_UNAVAILABLE; }
    }
    *out=f; return FGO_OK;
}
/* 1 when a line of the list is this name */
static int kept(const fgo_boot_files *f,const char *rel) {
    const size_t n=strlen(rel);
    for(const char *p=f->kept;p && *p;) { const size_t line=strcspn(p,"\n"); if(line==n && !_strnicmp(p,rel,n)) return 1; p+=line; if(*p) p++; }
    return 0;
}
int fgo_boot_files_resolve(fgo_boot_files *f,const char *guest,uint32_t write,uint32_t *root,char *rel,uint64_t cap) {
    if(!f || !guest || !root || !rel || cap<LIMIT || write>1 || strlen(guest)>=LIMIT) return fail(EINVAL);
    uint32_t chosen=write ? STATE:DATA; const char *tail=guest; char n[LIMIT];
    if((guest[0]=='Y' || guest[0]=='y') && guest[1]==':' && (guest[2]=='/' || guest[2]=='\\' || !guest[2])) {
        if(normalized(guest+2,n,1)) return -1;
        if(strlen(n)+9>=LIMIT) return fail(ENAMETOOLONG);
        strcpy(rel,"drive_y"); if(*n) { strcat(rel,"/"); strcat(rel,n); } chosen=STATE;
    } else {
        if(strlen(guest)>1 && guest[1]==':') {
            wchar_t w[LIMIT]; if(utf16(guest,w)) return -1;
            int found=0;
            const wchar_t *aliases[]={f->alias,f->roots[DATA],f->roots[STATE],f->roots[CACHE],f->roots[LOG]};
            for(unsigned i=0;i<5;i++) if(within(w,aliases[i])) { size_t skip=wcslen(aliases[i]); if(w[skip]=='\\') skip++;
                if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w+skip,-1,n,LIMIT,NULL,NULL)) return fail(EINVAL);
                tail=n; if(i>=2) chosen=i-1; found=1; break;
            }
            if(!found) return fail(EACCES);
        } else if(guest[0]=='/' || guest[0]=='\\') return fail(EACCES);
        char clean[LIMIT]; if(normalized(tail,clean,0)) return -1; strcpy(rel,clean);
        if(write && chosen==DATA) chosen=STATE;
        if(!write && chosen==DATA) { wchar_t p[LIMIT]; int check=host(f,STATE,rel,p,1); if(check && errno!=ENOENT) return -1; if(!check && GetFileAttributesW(p)!=INVALID_FILE_ATTRIBUTES) chosen=STATE; }
        if(!write && chosen==DATA && f->has_language && !_strnicmp(rel,"rom/",4) && !(f->keep_font && !_strnicmp(rel,"rom/font/",9)) && !kept(f,rel)) {   /* language pack: regular files under rom/ only */
            wchar_t p[LIMIT]; const int saved=errno;
            if(!host(f,LANG,rel,p,1)) { DWORD a=GetFileAttributesW(p); if(a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY)) chosen=LANG; }
            errno=saved;
        }
    }
    wchar_t check[LIMIT]; if(host(f,chosen,rel,check,1)) return -1; *root=chosen; return 0;
}
static int path(fgo_boot_files *f,const char *g,uint32_t writing,wchar_t *p) {
    char rel[LIMIT]; uint32_t root; if(fgo_boot_files_resolve(f,g,writing,&root,rel,sizeof rel)) return -1;
    if(writing && (root==DATA || !*rel)) return fail(EACCES); return host(f,root,rel,p,1);
}
fgo_boot_file *fgo_boot_files_open(fgo_boot_files *f,const char *g,const char *mode) {
    if(!f || !mode || !*mode || strlen(mode)>5 || !strchr("rwa",*mode)) { errno=EINVAL; return NULL; }
    uint32_t writing=strchr(mode,'w') || strchr(mode,'a') || strchr(mode,'+');
    unsigned plus=0,binary=0,text=0;
    for(const char *m=mode+1;*m;m++) { if(*m=='+') plus++; else if(*m=='b') binary++; else if(*m=='t') text++; else { errno=EINVAL; return NULL; } }
    if(plus>1 || binary>1 || text>1 || (binary && text)) { errno=EINVAL; return NULL; }
    wchar_t p[LIMIT],wm[8]; if(path(f,g,writing,p) || !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,mode,-1,wm,8)) return NULL;
    if(writing && !strchr(mode,'w') && GetFileAttributesW(p)==INVALID_FILE_ATTRIBUTES && !((g[0]=='Y' || g[0]=='y') && g[1]==':')) {
        uint32_t root; char rel[LIMIT]; if(fgo_boot_files_resolve(f,g,1,&root,rel,sizeof rel)) return NULL;
        if(root==STATE) { wchar_t source[LIMIT];
            int source_status=host(f,DATA,rel,source,1); if(source_status && errno!=ENOENT) return NULL;
            if(!source_status && GetFileAttributesW(source)!=INVALID_FILE_ATTRIBUTES && !CopyFileW(source,p,TRUE)) { win_error(GetLastError()); return NULL; }
        }
    }
    FILE *native=_wfopen(p,wm); if(!native) return NULL;
    fgo_boot_file *h=calloc(1,sizeof *h); if(!h) { int e=ENOMEM; fclose(native); errno=e; return NULL; }
    h->owner=f; h->native=native; h->writable=writing; h->next=f->files; f->files=h; return h;
}
int fgo_boot_files_open_descriptor(fgo_boot_files *f,const char *g,const char *mode,int *out) {
    if(!out) return fail(EINVAL); *out=-1;
    if(!f || !g || !mode || !*mode || !strchr("rwa",*mode)) return fail(EINVAL);
    unsigned plus=0;
    for(const char *m=mode+1;*m && *m!=',';m++) { if(*m=='+') plus++; else if(!strchr("btcnSRTDNx",*m)) return fail(EINVAL); }
    if(plus>1) return fail(EINVAL);
    uint32_t writing=*mode!='r' || plus;
    wchar_t p[LIMIT]; if(path(f,g,writing,p)) return -1;
    if(writing && *mode!='w' && GetFileAttributesW(p)==INVALID_FILE_ATTRIBUTES && !((g[0]=='Y' || g[0]=='y') && g[1]==':')) {
        uint32_t root; char rel[LIMIT]; if(fgo_boot_files_resolve(f,g,1,&root,rel,sizeof rel)) return -1;
        if(root==STATE) { wchar_t source[LIMIT];
            int source_status=host(f,DATA,rel,source,1); if(source_status && errno!=ENOENT) return -1;
            if(!source_status && GetFileAttributesW(source)!=INVALID_FILE_ATTRIBUTES && !CopyFileW(source,p,TRUE)) return win_error(GetLastError());
        }
    }
    int flags=_O_BINARY|_O_NOINHERIT;
    if(*mode=='r') flags|=plus?_O_RDWR:_O_RDONLY;
    else if(*mode=='w') flags|=(plus?_O_RDWR:_O_WRONLY)|_O_CREAT|_O_TRUNC;
    else flags|=(plus?_O_RDWR:_O_WRONLY)|_O_CREAT|_O_APPEND;
    int fd=-1; errno_t e=_wsopen_s(&fd,p,flags,_SH_DENYNO,_S_IREAD|_S_IWRITE);
    if(e) return fail(e);
    *out=fd; return 0;
}
_Static_assert((_O_WRONLY|_O_CREAT|_O_TRUNC)==0x301 && _SH_DENYNO==0x40 && (_S_IREAD|_S_IWRITE)==0x180,
               "Reached UCRT open/share/permission constants");
int fgo_boot_files_fd_open(fgo_boot_files *f,const char *g,int flags,int share,int permissions,int secure,int *out) {
    if(!out){errno=EINVAL;return EINVAL;}*out=-1;
    if(!f||!g){errno=EINVAL;return EINVAL;}
    for(raw_fd *h=f->raw_fds;h;h=h->next)if(h->uncertain){errno=EBUSY;return EBUSY;}
    /* SDK corecrt_io.h _sopen_dispatch, actual LanInstall139960 parameters.
       Keep the native default text/binary mode: do not add unsupported flags. */
    if(flags!=(_O_WRONLY|_O_CREAT|_O_TRUNC)||share!=_SH_DENYNO||permissions!=(_S_IREAD|_S_IWRITE)||secure!=0){errno=ENOTSUP;return ENOTSUP;}
    wchar_t p[LIMIT];if(path(f,g,1,p))return errno;
    /* Allocate the registry owner before an irreversible native open. */
    raw_fd *h=calloc(1,sizeof *h);if(!h){errno=ENOMEM;return ENOMEM;}h->native=-1;
    errno_t status=_wsopen_s(&h->native,p,flags,share,permissions);
    if(status){
        if(h->native>=0){h->uncertain=1;h->next=f->raw_fds;f->raw_fds=h;}else free(h);
        errno=status;return status;
    }
    if(h->native<0){free(h);errno=EIO;return EIO;}
    h->next=f->raw_fds;f->raw_fds=h;*out=h->native;return 0;
}
int fgo_boot_files_fd_close(fgo_boot_files *f,int descriptor) {
    if(!f)return fail(EINVAL);
    raw_fd **p=&f->raw_fds;while(*p&&(*p)->native!=descriptor)p=&(*p)->next;
    if(!*p)return fail(EBADF);raw_fd *h=*p;
    if(h->uncertain)return fail(EBUSY);
    /* A native failure may have consumed/recycled its integer. Retain the
       uncertainty and never call _close on that integer a second time. */
    if(_close(h->native)){h->uncertain=1;return -1;}
    *p=h->next;free(h);return 0;
}
int fgo_boot_files_stat(fgo_boot_files *f,const char *g,fgo_boot_file_info *out) {
    if(!out) return fail(EINVAL); wchar_t p[LIMIT]; struct _stat64 s;
    if(path(f,g,0,p) || _wstat64(p,&s)) return -1;
    *out=(fgo_boot_file_info){(uint64_t)s.st_size,s.st_atime,s.st_mtime,s.st_ctime,s.st_dev,s.st_rdev,s.st_ino,s.st_mode,s.st_nlink,s.st_uid,s.st_gid}; return 0;
}
/* A scanner that has just seen a plain file written holds it for a few milliseconds, and the game saves its settings by
   moving a new file over the old one: such an operation is tried again for a tenth of a second. */
static int plain_file(const wchar_t *p) { const DWORD a=GetFileAttributesW(p); return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY); }
static int again(unsigned *tries,int held,const wchar_t *p) { if(!held || *tries>=10 || !plain_file(p)) return 0; ++*tries; Sleep(10); return 1; }
int fgo_boot_files_mkdir(fgo_boot_files *f,const char *g) { wchar_t p[LIMIT]; return path(f,g,1,p) ? -1:_wmkdir(p); }
int fgo_boot_files_rmdir(fgo_boot_files *f,const char *g) { wchar_t p[LIMIT]; return path(f,g,1,p) ? -1:_wrmdir(p); }
int fgo_boot_files_remove(fgo_boot_files *f,const char *g) { wchar_t p[LIMIT]; if(path(f,g,1,p)) return -1; for(unsigned n=0;;) { if(!_wremove(p)) return 0; if(!again(&n,errno==EACCES,p)) return -1; } }
int fgo_boot_files_move(fgo_boot_files *f,const char *a,const char *b,uint32_t flags,uint32_t *error) {
    wchar_t pa[LIMIT],pb[LIMIT]; *error=0;
    if(!f || !a || !b || (flags&~(uint32_t)(MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))) { *error=ERROR_INVALID_PARAMETER; return -1; }
    if(path(f,a,1,pa) || path(f,b,1,pb)) { *error=errno==ENOENT?ERROR_PATH_NOT_FOUND:ERROR_ACCESS_DENIED; return -1; }
    const DWORD target=GetFileAttributesW(pb); const int folder=target!=INVALID_FILE_ATTRIBUTES && (target&FILE_ATTRIBUTE_DIRECTORY);
    for(unsigned n=0;;) { if(MoveFileExW(pa,pb,flags)) return 0; const DWORD e=GetLastError(); if(folder || !again(&n,e==ERROR_ACCESS_DENIED || e==ERROR_SHARING_VIOLATION,pa)) { *error=e; return -1; } }
}
int fgo_boot_files_rename(fgo_boot_files *f,const char *a,const char *b) { wchar_t pa[LIMIT],pb[LIMIT]; if(path(f,a,1,pa) || path(f,b,1,pb)) return -1; for(unsigned n=0;;) { if(!_wrename(pa,pb)) return 0; if(!again(&n,errno==EACCES,pa)) return -1; } }
uint64_t fgo_boot_files_read(fgo_boot_file *h,void *p,uint64_t size,uint64_t count) { if(!h || !h->native || !p || size>SIZE_MAX || count>SIZE_MAX || (size && count>SIZE_MAX/size)) { errno=EINVAL; return 0; } return fread(p,(size_t)size,(size_t)count,h->native); }
uint64_t fgo_boot_files_write(fgo_boot_file *h,const void *p,uint64_t size,uint64_t count) { if(!h || !h->native || !p || size>SIZE_MAX || count>SIZE_MAX || (size && count>SIZE_MAX/size)) { errno=EINVAL; return 0; } if(!h->writable) { errno=EACCES; return 0; } return fwrite(p,(size_t)size,(size_t)count,h->native); }
int fgo_boot_files_seek(fgo_boot_file *h,int64_t off,uint32_t origin) { if(!h || !h->native || origin>2) return fail(EINVAL); return _fseeki64(h->native,off,(int)origin); }
int64_t fgo_boot_files_tell(fgo_boot_file *h) { if(!h || !h->native) return fail(EINVAL); return _ftelli64(h->native); }
int fgo_boot_files_flush(fgo_boot_file *h) { if(!h || !h->native) return fail(EINVAL); return fflush(h->native); }
int fgo_boot_files_close(fgo_boot_file *h) { if(!h || !h->native) return fail(EINVAL); if(h->transferred) return fail(EBUSY); fgo_boot_file **p=&h->owner->files; while(*p && *p!=h) p=&(*p)->next; if(!*p) return fail(EINVAL); *p=h->next; int r=fclose(h->native); free(h); return r; }
void *fgo_boot_files_borrow_native_file(fgo_boot_file *h) { if(!h || !h->native) { errno=EINVAL; return NULL; } return h->native; }
void *fgo_boot_files_transfer_native_file(fgo_boot_file *h) { if(!h || !h->native || h->transferred) { errno=EINVAL; return NULL; } h->transferred=1; return h->native; }
int fgo_boot_files_native_closed(fgo_boot_file *h) { if(!h || !h->native || !h->transferred) return fail(EINVAL); fgo_boot_file **p=&h->owner->files; while(*p && *p!=h) p=&(*p)->next; if(!*p) return fail(EINVAL); *p=h->next; h->native=NULL; free(h); return 0; }
fgo_boot_file *fgo_boot_files_lookup_native_file(fgo_boot_files *f,const void *p) { if(f) for(fgo_boot_file *h=f->files;h;h=h->next) if(h->native==p) return h; errno=EBADF; return NULL; }
static int entry(fgo_boot_find *h,fgo_boot_file_entry *out) {
    char name[1024]; if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,h->entry.name,-1,name,sizeof name,NULL,NULL)) return fail(EILSEQ);
    if(!strcmp(name,".") || !strcmp(name,"..")) return 1;
    char child[LIMIT]; if(strlen(h->directory)+strlen(name)+2>=LIMIT) return 1;
    strcpy(child,h->directory); if(*child) strcat(child,"/"); strcat(child,name);
    wchar_t p[LIMIT]; if(host(h->owner,h->root,child,p,0)) return 1;
    memset(out,0,sizeof *out); strcpy(out->name,name); out->bytes=h->entry.size; out->attributes=h->entry.attrib;
    out->created_seconds=h->entry.time_create; out->accessed_seconds=h->entry.time_access; out->modified_seconds=h->entry.time_write; return 0;
}
int fgo_boot_files_find_next(fgo_boot_find *h,fgo_boot_file_entry *out) { if(!h || !out) return fail(EINVAL); while(!_wfindnext64(h->native,&h->entry)) { int r=entry(h,out); if(r<=0) return r; } return -1; }
fgo_boot_find *fgo_boot_files_find_first(fgo_boot_files *f,const char *pattern,fgo_boot_file_entry *out) {
    if(!f || !pattern || !out || strlen(pattern)>=LIMIT) { errno=EINVAL; return NULL; }
    char dir[LIMIT],rel[LIMIT]; strcpy(dir,pattern); char *a=strrchr(dir,'/'),*b=strrchr(dir,'\\'),*cut=a; if(b && (!cut || b>cut)) cut=b;
    const char *mask="*"; if(cut) { *cut=0; mask=cut+1; } else { mask=pattern; *dir=0; }
    if(!*mask || strchr(mask,':') || strchr(mask,'\\') || strchr(mask,'/')) { errno=EACCES; return NULL; }
    uint32_t root; wchar_t p[LIMIT],wm[LIMIT]; if(fgo_boot_files_resolve(f,dir,0,&root,rel,sizeof rel) || host(f,root,rel,p,0) || utf16(mask,wm)) return NULL;
    if(wcslen(p)+wcslen(wm)+2>=LIMIT) { errno=ENAMETOOLONG; return NULL; } wcscat(p,L"\\"); wcscat(p,wm);
    fgo_boot_find *h=calloc(1,sizeof *h); if(!h) return NULL;
    h->owner=f; h->root=root; strcpy(h->directory,rel); h->native=_wfindfirst64(p,&h->entry);
    if(h->native==-1) { free(h); return NULL; }
    h->next=f->finds; f->finds=h;
    int e=entry(h,out); if(e && (e<0 || fgo_boot_files_find_next(h,out))) { int saved=errno; fgo_boot_files_find_close(h); errno=saved; return NULL; } return h;
}
int fgo_boot_files_find_close(fgo_boot_find *h) { if(!h) return fail(EINVAL); fgo_boot_find **p=&h->owner->finds; while(*p && *p!=h) p=&(*p)->next; if(!*p) return fail(EINVAL); *p=h->next; int r=_findclose(h->native); free(h); return r; }
int fgo_boot_files_app_directory(fgo_boot_files *f,char *out,uint64_t cap,uint64_t *required) { if(!f || !required || cap>INT_MAX) return fail(EINVAL); int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,f->alias,-1,NULL,0,NULL,NULL); if(!n) return fail(EILSEQ); *required=(uint64_t)n; if(!out || cap<(uint64_t)n) return fail(ERANGE); return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,f->alias,-1,out,(int)cap,NULL,NULL) ? 0:fail(EILSEQ); }
int fgo_boot_files_destroy(fgo_boot_files *f) { if(!f) return fail(EINVAL); for(fgo_boot_file *h=f->files;h;h=h->next) if(h->transferred) return fail(EBUSY); for(raw_fd *h=f->raw_fds;h;h=h->next)if(h->uncertain)return fail(EBUSY); while(f->raw_fds)if(fgo_boot_files_fd_close(f,f->raw_fds->native))return -1; int result=0,saved=0; while(f->files) if(fgo_boot_files_close(f->files)) { result=-1;saved=errno; } while(f->finds) if(fgo_boot_files_find_close(f->finds)) { result=-1;saved=errno; } if(result) { errno=saved; return result; } free(f->kept); free(f); return 0; }
