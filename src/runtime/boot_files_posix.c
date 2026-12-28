/* POSIX implementation of boot_files.h (Linux): the same C06 contract as boot_files.c.
 *
 * Differences that the host requires, none visible to the guest:
 * - Roots are absolute POSIX paths resolved with realpath (a symbolic link in a root itself is accepted, e.g. Bazzite's
 *   /home -> /var/home); below a root no component may be a symbolic link (the Windows reparse-point rule).
 * - The game was made for a case-insensitive file system: each component of a guest path that does not exist with its
 *   exact spelling is matched case-insensitively against its directory (exact spelling first; an ambiguous match, two
 *   names differing only by case, fails with EACCES rather than guessing).
 * - The guest's application directory (GetCurrentDirectory, GetModuleFileName) is the configured Windows-form alias.
 * Guest names keep the Windows rules (denied tokens, device names, trailing dot or space), applied before any host access. */
#define _GNU_SOURCE
#include "boot_files.h"
#include "game_archive.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <pthread.h>
enum { DATA=0,STATE=1,CACHE=2,LOG=3,LANG=4,LIMIT=4096 };
/* the Win32 values the caller reports to the guest (winerror.h, WinBase.h) */
enum { W_ERROR_FILE_NOT_FOUND=2, W_ERROR_PATH_NOT_FOUND=3, W_ERROR_ACCESS_DENIED=5, W_ERROR_NOT_SAME_DEVICE=17,
       W_ERROR_INVALID_PARAMETER=87, W_ERROR_DISK_FULL=112, W_ERROR_ALREADY_EXISTS=183,
       W_MOVEFILE_REPLACE_EXISTING=1, W_MOVEFILE_WRITE_THROUGH=8 };
typedef struct raw_fd { int native; uint32_t uncertain; struct raw_fd *next; } raw_fd;
/* The mounted game archive (game_archive.h; the PS4 package carries App/rom as one): its entries are read-only files and
   directories below its base folder, served by the host calls below as if they were on disk. An archived path is the
   archive's (it is the authority for its tree); other paths, and every write, are the host file system's. The guest sees
   the same names, sizes and modes as on a desktop installation. Nothing changes when no archive is mounted. */
static fgo_archive *archive; static const char *archive_base; static size_t archive_base_len;
static unsigned char *archive_on_host; /* per archived directory: it also exists on the host (looked up once) */
static void archive_attach(void) {
    fgo_archive *a=fgo_archive_mounted(&archive_base);
    if(a==archive) return;
    unsigned char *on_host=a ? calloc(fgo_archive_dir_count(a),1) : NULL; if(a && !on_host) return;
    for(uint32_t d=0;a && d<fgo_archive_dir_count(a);++d) {
        char p[LIMIT]; const char *rel=fgo_archive_dir_path(a,d); struct stat st;
        if(snprintf(p,sizeof p,"%s%s%s",archive_base,*rel?"/":"",rel)<(int)sizeof p && !stat(p,&st) && S_ISDIR(st.st_mode)) on_host[d]=1;
    }
    archive_on_host=on_host; archive_base_len=a ? strlen(archive_base) : 0; archive=a;
}
static int archived(const char *p,uint32_t *index) {
    if(!archive || strncmp(p,archive_base,archive_base_len) || (p[archive_base_len] && p[archive_base_len]!='/')) return FGO_ARCHIVE_NONE;
    return fgo_archive_lookup(archive,p+archive_base_len,index);
}
static void archive_stat(int kind,uint32_t index,struct stat *st) {
    memset(st,0,sizeof *st); st->st_nlink=1;
    if(kind==FGO_ARCHIVE_FILE) { fgo_archive_file_info i; fgo_archive_file(archive,index,&i);
        st->st_mode=S_IFREG|0644; st->st_size=(off_t)i.size; st->st_mtim.tv_sec=st->st_atim.tv_sec=st->st_ctim.tv_sec=(time_t)i.mtime; }
    else st->st_mode=S_IFDIR|0755;
}
/* lstat / stat: an archived file is the archive's; an archived directory is the host's where it also exists there */
static int v_lstat(const char *p,struct stat *st) {
    uint32_t i; const int kind=archived(p,&i);
    if(kind==FGO_ARCHIVE_FILE || (kind==FGO_ARCHIVE_DIR && (!archive_on_host[i] || lstat(p,st)))) { archive_stat(kind,i,st); return 0; }
    return kind==FGO_ARCHIVE_DIR ? 0 : lstat(p,st);
}
static int v_stat(const char *p,struct stat *st) {
    uint32_t i; const int kind=archived(p,&i);
    if(kind==FGO_ARCHIVE_FILE || (kind==FGO_ARCHIVE_DIR && (!archive_on_host[i] || stat(p,st)))) { archive_stat(kind,i,st); return 0; }
    return kind==FGO_ARCHIVE_DIR ? 0 : stat(p,st);
}
/* a directory's names: the archive's entries, then the host directory's (without those the archive also has) */
typedef struct { DIR *native; int archived; uint32_t dir,next; char path[LIMIT]; } v_dir;
static v_dir *v_opendir(const char *p) {
    uint32_t i=0; const int kind=archived(p,&i);
    if(kind==FGO_ARCHIVE_FILE) { errno=ENOTDIR; return NULL; }
    DIR *native=kind==FGO_ARCHIVE_DIR && !archive_on_host[i] ? NULL : opendir(p);
    if(!native && kind!=FGO_ARCHIVE_DIR) return NULL;
    v_dir *d=calloc(1,sizeof *d); if(!d) { if(native) closedir(native); errno=ENOMEM; return NULL; }
    d->native=native; d->archived=kind==FGO_ARCHIVE_DIR; d->dir=i; snprintf(d->path,sizeof d->path,"%s",p); return d;
}
static const char *v_readdir(v_dir *d) {
    if(d->archived && d->next<fgo_archive_dir_entries(archive,d->dir)) return fgo_archive_dir_entry(archive,d->dir,d->next++,NULL,NULL);
    for(struct dirent *e;d->native && (e=readdir(d->native));) {
        uint32_t i; char full[LIMIT];
        if(d->archived && snprintf(full,sizeof full,"%s/%s",d->path,e->d_name)<(int)sizeof full && archived(full,&i)) continue;
        return e->d_name;
    }
    return NULL;
}
static int v_closedir(v_dir *d) { const int r=d->native ? closedir(d->native) : 0; free(d); return r; }
struct fgo_boot_files { char roots[5][LIMIT],alias[LIMIT]; uint32_t has_language,keep_font; char *kept; fgo_boot_file *files; fgo_boot_find *finds; raw_fd *raw_fds; };
struct fgo_boot_file { fgo_boot_files *owner; FILE *native; uint32_t writable,transferred; struct fgo_boot_file *next; };
struct fgo_boot_find { fgo_boot_files *owner; v_dir *native; uint32_t root; char directory[LIMIT],host_directory[LIMIT],mask[LIMIT]; struct fgo_boot_find *next; };
static int fail(int e) { errno=e; return -1; }
static int within(const char *path,const char *root) {
    size_t n=strlen(root); return strlen(path)>=n && !strncmp(path,root,n) && (!path[n] || path[n]=='/');
}
/* the Windows-form alias compares case-insensitively with either separator */
static int within_alias(const char *path,const char *alias,size_t *skip) {
    size_t n=strlen(alias);
    if(strlen(path)<n) return 0;
    for(size_t i=0;i<n;i++) {
        char a=path[i]=='/'?'\\':path[i],b=alias[i]=='/'?'\\':alias[i];
        if(tolower((unsigned char)a)!=tolower((unsigned char)b)) return 0;
    }
    if(path[n] && path[n]!='/' && path[n]!='\\') return 0;
    *skip=n+(path[n]?1:0); return 1;
}
static int screen_art_container(const char *low) { /* see boot_files.c (a project decision) */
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
/* the guest name rules of boot_files.c, unchanged */
/* state_drive 3: not a name of the game but where the player keeps a root. A player called Jaime has a folder of that name:
   there "aime" denies only when it stands by itself. */
static int own_word(const char *low,const char *word) {
    for(const char *p=low;(p=strstr(p,word));p++) if(!((p[-1]>='a' && p[-1]<='z') || (unsigned char)p[-1]>=128)) return 1; /* low starts with '/' */
    return 0;
}
static int normalized(const char *input,char *out,int state_drive) {
    if(!input || strlen(input)>=LIMIT) return fail(EINVAL);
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
        if(state_drive!=1 && !strcmp(denied[i],"aime") && (state_drive==3 ? !own_word(low,"aime") : screen_art_container(low))) continue;
        return fail(EACCES);
    }
    p=out; while(*p) { const char *s=p; while(*p && *p!='/') p++; size_t n=(size_t)(p-s), stem=0; while(stem<n && s[stem]!='.') stem++;
        if((stem==3 && (!strncasecmp(s,"con",3) || !strncasecmp(s,"prn",3) || !strncasecmp(s,"aux",3) || !strncasecmp(s,"nul",3))) ||
           (stem==4 && (!strncasecmp(s,"com",3) || !strncasecmp(s,"lpt",3)) && s[3]>='0' && s[3]<='9')) return fail(EACCES);
        if(*p) p++;
    }
    return 0;
}
/* Case-insensitive matching reads the directory. The game probes many names that do not exist (a miss always scans), in
   directories of up to ~14,000 entries (rom/sprite), so each directory's listing is kept: names sorted case-insensitively,
   reused while the directory's modification time (seconds and nanoseconds) is unchanged, which an entry's creation,
   removal or rename changes. A listing that cannot be cached is read directly, as before. */
typedef struct { char *dir; long long sec,nsec; char **names; size_t count; } dir_listing;
enum { LISTINGS=128 };
static dir_listing listings[LISTINGS]; static size_t listing_next;
static pthread_mutex_t listing_lock=PTHREAD_MUTEX_INITIALIZER;
static int name_order(const void *a,const void *b) { return strcasecmp(*(char *const *)a,*(char *const *)b); }
static void listing_free(dir_listing *l) { for(size_t i=0;i<l->count;++i) free(l->names[i]); free(l->names); free(l->dir); memset(l,0,sizeof *l); }
/* the listing of dir, built when absent or stale (lock held); NULL when it cannot be built */
static dir_listing *listing_of(const char *dir) {
    struct stat st; if(v_lstat(dir,&st)) return NULL;
    for(size_t i=0;i<LISTINGS;++i) {
        dir_listing *l=&listings[i];
        if(l->dir && !strcmp(l->dir,dir)) {
            if(l->sec==(long long)st.st_mtim.tv_sec && l->nsec==(long long)st.st_mtim.tv_nsec) return l;
            listing_free(l); break;
        }
    }
    v_dir *d=v_opendir(dir); if(!d) return NULL;
    size_t count=0,cap=64; char **names=malloc(cap*sizeof *names); const char *e; int ok=names!=NULL;
    while(ok && (e=v_readdir(d))) {
        if(count==cap) { char **more=realloc(names,(cap*=2)*sizeof *names); if(!more) { ok=0; break; } names=more; }
        if(!(names[count]=strdup(e))) { ok=0; break; }
        ++count;
    }
    v_closedir(d);
    char *key=ok?strdup(dir):NULL;
    if(!key) { for(size_t i=0;i<count;++i) free(names[i]); free(names); return NULL; }
    qsort(names,count,sizeof *names,name_order);
    dir_listing *l=NULL;
    for(size_t i=0;i<LISTINGS && !l;++i) if(!listings[i].dir) l=&listings[i];
    if(!l) { l=&listings[listing_next++%LISTINGS]; listing_free(l); }
    l->dir=key; l->sec=(long long)st.st_mtim.tv_sec; l->nsec=(long long)st.st_mtim.tv_nsec; l->names=names; l->count=count;
    return l;
}
/* one component inside dir: the exact name, else the single case-insensitive match. 0 found (out = the host name),
   ENOENT none, EACCES ambiguous. */
static int match_component(const char *dir,const char *name,char *out,size_t cap) {
    char full[LIMIT];
    if(snprintf(full,sizeof full,"%s/%s",dir,name)>=(int)sizeof full) return ENAMETOOLONG;
    struct stat st;
    if(!v_lstat(full,&st)) { snprintf(out,cap,"%s",name); return 0; }
    if(errno!=ENOENT) return errno;
    int found=0;
    pthread_mutex_lock(&listing_lock);
    dir_listing *l=listing_of(dir);
    if(l) {
        size_t lo=0,hi=l->count; /* the first name not ordered before `name` */
        while(lo<hi) { size_t mid=lo+(hi-lo)/2; if(strcasecmp(l->names[mid],name)<0) lo=mid+1; else hi=mid; }
        for(size_t i=lo;i<l->count && !strcasecmp(l->names[i],name) && found<2;++i) if(!found++) snprintf(out,cap,"%s",l->names[i]);
        pthread_mutex_unlock(&listing_lock);
        return found==1 ? 0 : found ? EACCES : ENOENT;
    }
    pthread_mutex_unlock(&listing_lock);
    v_dir *d=v_opendir(dir); if(!d) return errno==ENOTDIR ? ENOTDIR : ENOENT;
    const char *e;
    while((e=v_readdir(d))) if(!strcasecmp(e,name)) { if(found++) break; snprintf(out,cap,"%s",e); }
    v_closedir(d);
    return found==1 ? 0 : found ? EACCES : ENOENT;
}
/* root + relative (normalised, '/'-separated): each component resolved case-insensitively, no symbolic link, every
   component but the last a directory. absent: a missing last component is accepted (its spelling kept). */
static int guard_resolve(const char *root,const char *relative,char *path,int absent) {
    if(strlen(root)>=LIMIT) return fail(ENAMETOOLONG);
    strcpy(path,root);
    const char *p=relative;
    while(*p) {
        const char *s=p; while(*p && *p!='/') p++;
        char name[LIMIT]; size_t n=(size_t)(p-s); memcpy(name,s,n); name[n]=0;
        const int last=!*p;
        char host_name[LIMIT]; int r=match_component(path,name,host_name,sizeof host_name);
        if(r==ENOENT && last && absent) { snprintf(host_name,sizeof host_name,"%s",name); r=0; }
        else if(r) return fail(r);
        if(strlen(path)+strlen(host_name)+2>=LIMIT) return fail(ENAMETOOLONG);
        strcat(path,"/"); strcat(path,host_name);
        struct stat st;
        if(!v_lstat(path,&st)) {
            if(S_ISLNK(st.st_mode)) return fail(EACCES);
            if(!last && !S_ISDIR(st.st_mode)) return fail(ENOTDIR);
        } else if(!(last && absent && errno==ENOENT)) return fail(errno==EACCES?EACCES:ENOENT);
        if(*p) p++;
    }
    return 0;
}
static int host(fgo_boot_files *f,uint32_t root,const char *relative,char *path,int absent) {
    if(!f || root>LANG || (root==LANG && !f->has_language)) return fail(EINVAL);
    char n[LIMIT]; if(normalized(relative,n,root==STATE?2:0)) return -1;
    return guard_resolve(f->roots[root],n,path,absent);
}
static int exists(const char *p) { struct stat st; return !v_lstat(p,&st); }
static int is_dir(const char *p) { struct stat st; return !v_stat(p,&st) && S_ISDIR(st.st_mode); }
static int canonical_root(const char *in,char *out) {
    if(!in || in[0]!='/' || strlen(in)>=LIMIT) return fail(EINVAL);
    char real[PATH_MAX]; uint32_t i;
    if(!realpath(in,real)) { if(archived(in,&i)!=FGO_ARCHIVE_DIR || strlen(in)>=sizeof real) return -1; strcpy(real,in); } /* a root inside the archive */
    if(strlen(real)>=LIMIT) return fail(ENAMETOOLONG);
    if(!is_dir(real)) return fail(ENOTDIR);
    strcpy(out,real); return 0;
}
fgo_status fgo_boot_files_create(const fgo_boot_files_desc *d,fgo_boot_files **out) {
    if(!d || !out) { errno=EINVAL; return FGO_INVALID; } *out=NULL;
    const char *r[]={d->data_root_utf8,d->state_root_utf8,d->cache_root_utf8,d->log_root_utf8};
    fgo_boot_files *f=calloc(1,sizeof *f); if(!f) return FGO_UNAVAILABLE;
    archive_attach();
    for(unsigned i=0;i<4;i++) {
        if(canonical_root(r[i],f->roots[i])) { free(f); return FGO_INVALID; }
        char safe[LIMIT]; if(normalized(f->roots[i],safe,3)) { free(f); return FGO_INVALID; }
        for(unsigned j=0;j<i;j++) if(within(f->roots[i],f->roots[j]) || within(f->roots[j],f->roots[i])) { free(f); errno=EACCES; return FGO_INVALID; }
    }
    /* the alias is the guest's own (Windows-form) application directory: a drive letter, a colon, a separator */
    const char *a=d->guest_app_root_utf8;
    if(!a || strlen(a)<3 || strlen(a)>=LIMIT || !isalpha((unsigned char)a[0]) || a[1]!=':' || (a[2]!='\\' && a[2]!='/') || strchr(a+2,':')) { free(f); errno=EACCES; return FGO_INVALID; }
    strcpy(f->alias,a); for(char *p=f->alias;*p;p++) if(*p=='/') *p='\\';
    { size_t n=strlen(f->alias); while(n>3 && f->alias[n-1]=='\\') f->alias[--n]=0; }
    if(d->language_root_utf8) {   /* read-only data like DATA: never one of the write roots */
        if(canonical_root(d->language_root_utf8,f->roots[LANG])) { free(f); return FGO_INVALID; }
        for(unsigned j=STATE;j<=LOG;j++) if(within(f->roots[LANG],f->roots[j]) || within(f->roots[j],f->roots[LANG])) { free(f); errno=EACCES; return FGO_INVALID; }
        f->has_language=1;f->keep_font=d->language_keeps_game_font!=0;
        if(d->language_kept_utf8 && !(f->kept=strdup(d->language_kept_utf8))) { free(f); return FGO_UNAVAILABLE; }
    }
    *out=f; return FGO_OK;
}
/* 1 when a line of the list is this name */
static int kept(const fgo_boot_files *f,const char *rel) {
    const size_t n=strlen(rel);
    for(const char *p=f->kept;p && *p;) { const size_t line=strcspn(p,"\n"); if(line==n && !strncasecmp(p,rel,n)) return 1; p+=line; if(*p) p++; }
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
            size_t skip=0; if(!within_alias(guest,f->alias,&skip)) return fail(EACCES);
            snprintf(n,sizeof n,"%s",guest+skip); tail=n;
        } else if(guest[0]=='/' || guest[0]=='\\') return fail(EACCES);
        char clean[LIMIT]; if(normalized(tail,clean,0)) return -1; strcpy(rel,clean);
        if(write && chosen==DATA) chosen=STATE;
        if(!write && chosen==DATA) { char p[LIMIT]; int check=host(f,STATE,rel,p,1); if(check && errno!=ENOENT) return -1; if(!check && exists(p)) chosen=STATE; }
        if(!write && chosen==DATA && f->has_language && !strncasecmp(rel,"rom/",4) && !(f->keep_font && !strncasecmp(rel,"rom/font/",9)) && !kept(f,rel)) {
            char p[LIMIT]; const int saved=errno;
            if(!host(f,LANG,rel,p,1)) { struct stat st; if(!v_stat(p,&st) && S_ISREG(st.st_mode)) chosen=LANG; }
            errno=saved;
        }
    }
    char check[LIMIT]; if(host(f,chosen,rel,check,1)) return -1; *root=chosen; return 0;
}
static int path(fgo_boot_files *f,const char *g,uint32_t writing,char *p) {
    char rel[LIMIT]; uint32_t root; if(fgo_boot_files_resolve(f,g,writing,&root,rel,sizeof rel)) return -1;
    if(writing && (root==DATA || !*rel)) return fail(EACCES); return host(f,root,rel,p,1);
}
/* copy-on-write: a file of the game directory that is opened for update is first copied into the state root */
static int copy_archived(uint32_t file,const char *to) {
    int out=open(to,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0666); if(out<0) return -1;
    char buf[65536]; uint64_t at=0; int64_t n; int e=0;
    while((n=fgo_archive_read(archive,file,at,buf,sizeof buf))>0) { at+=(uint64_t)n; char *q=buf; while(n>0) { ssize_t w=write(out,q,(size_t)n); if(w<0) { e=errno; break; } q+=w; n-=w; } if(e) break; }
    if(n<0 && !e) e=errno;
    if(close(out) && !e) e=errno;
    if(e) { unlink(to); return fail(e); }
    return 0;
}
static int copy_new(const char *from,const char *to) {
    uint32_t file; if(archived(from,&file)==FGO_ARCHIVE_FILE) return copy_archived(file,to);
    int in=open(from,O_RDONLY|O_CLOEXEC); if(in<0) return -1;
    int out=open(to,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0666); if(out<0) { int e=errno; close(in); return fail(e); }
    char buf[65536]; ssize_t n; int e=0;
    while((n=read(in,buf,sizeof buf))>0) { char *q=buf; while(n>0) { ssize_t w=write(out,q,(size_t)n); if(w<0) { e=errno; break; } q+=w; n-=w; } if(e) break; }
    if(n<0) e=errno;
    close(in); if(close(out) && !e) e=errno;
    if(e) { unlink(to); return fail(e); }
    return 0;
}
static int prepare_update(fgo_boot_files *f,const char *g,const char *p,int truncating) {
    if(truncating || exists(p) || ((g[0]=='Y' || g[0]=='y') && g[1]==':')) return 0;
    uint32_t root; char rel[LIMIT]; if(fgo_boot_files_resolve(f,g,1,&root,rel,sizeof rel)) return -1;
    if(root==STATE) { char source[LIMIT];
        int source_status=host(f,DATA,rel,source,1); if(source_status && errno!=ENOENT) return -1;
        if(!source_status && exists(source) && copy_new(source,p)) return -1;
    }
    return 0;
}
fgo_boot_file *fgo_boot_files_open(fgo_boot_files *f,const char *g,const char *mode) {
    if(!f || !mode || !*mode || strlen(mode)>5 || !strchr("rwa",*mode)) { errno=EINVAL; return NULL; }
    uint32_t writing=strchr(mode,'w') || strchr(mode,'a') || strchr(mode,'+');
    unsigned plus=0,binary=0,text=0;
    for(const char *m=mode+1;*m;m++) { if(*m=='+') plus++; else if(*m=='b') binary++; else if(*m=='t') text++; else { errno=EINVAL; return NULL; } }
    if(plus>1 || binary>1 || text>1 || (binary && text)) { errno=EINVAL; return NULL; }
    char p[LIMIT]; if(path(f,g,writing,p)) return NULL;
    if(writing && prepare_update(f,g,p,strchr(mode,'w')!=NULL)) return NULL;
    char m[8]; size_t k=0; for(const char *q=mode;*q && k<6;q++) if(*q!='t') m[k++]=*q; m[k++]='e'; m[k]=0; /* close-on-exec; no text mode on POSIX */
    uint32_t entry; const int kind=writing ? FGO_ARCHIVE_NONE : archived(p,&entry);
    if(kind==FGO_ARCHIVE_DIR) { errno=EACCES; return NULL; }
    FILE *native=kind==FGO_ARCHIVE_FILE ? fgo_archive_fopen(archive,entry) : fopen(p,m); if(!native) return NULL;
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
    char p[LIMIT]; if(path(f,g,writing,p)) return -1;
    if(writing && prepare_update(f,g,p,*mode=='w')) return -1;
    int flags=O_CLOEXEC;
    if(*mode=='r') flags|=plus?O_RDWR:O_RDONLY;
    else if(*mode=='w') flags|=(plus?O_RDWR:O_WRONLY)|O_CREAT|O_TRUNC;
    else flags|=(plus?O_RDWR:O_WRONLY)|O_CREAT|O_APPEND;
    { uint32_t entry; const int kind=archived(p,&entry);
      if(kind==FGO_ARCHIVE_DIR) return fail(EACCES);
      if(kind==FGO_ARCHIVE_FILE && !writing) return fail(ENOTSUP); } /* no host descriptor: fgo_boot_files_open_archived */
    int fd=open(p,flags,0666); if(fd<0) return -1;
    struct stat st; if(!fstat(fd,&st) && S_ISDIR(st.st_mode)) { close(fd); return fail(EACCES); } /* the UCRT refuses a directory */
    *out=fd; return 0;
}
/* archived files opened for the owned runtime's streams: tokens 0x40000000 + slot (never a host descriptor) */
enum { ARCHIVED_BASE=0x40000000, ARCHIVED_MAX=4096 };
typedef struct { uint32_t used,file; uint64_t position; } archived_open;
static archived_open opened[ARCHIVED_MAX]; static pthread_mutex_t opened_lock=PTHREAD_MUTEX_INITIALIZER;
static archived_open *opened_of(intptr_t token) {
    if(token<ARCHIVED_BASE || token>=ARCHIVED_BASE+ARCHIVED_MAX || !opened[token-ARCHIVED_BASE].used) { errno=EBADF; return NULL; }
    return &opened[token-ARCHIVED_BASE];
}
int fgo_boot_files_open_archived(fgo_boot_files *f,const char *g,const char *mode,intptr_t *token) {
    if(!token || !f || !g || !mode || *mode!='r' || strchr(mode,'+')) return fail(EINVAL);
    *token=-1;
    char p[LIMIT]; uint32_t entry; if(path(f,g,0,p)) return -1;
    if(archived(p,&entry)!=FGO_ARCHIVE_FILE) return fail(ENOENT);
    pthread_mutex_lock(&opened_lock);
    for(size_t i=0;i<ARCHIVED_MAX;++i) if(!opened[i].used) {
        opened[i]=(archived_open){1,entry,0}; pthread_mutex_unlock(&opened_lock); *token=ARCHIVED_BASE+(intptr_t)i; return 0;
    }
    pthread_mutex_unlock(&opened_lock); return fail(EMFILE);
}
long long fgo_boot_files_archived_read(intptr_t token,void *buffer,size_t bytes) {
    pthread_mutex_lock(&opened_lock); archived_open *o=opened_of(token); archived_open copy; if(o) copy=*o; pthread_mutex_unlock(&opened_lock);
    if(!o) return -1;
    const int64_t got=fgo_archive_read(archive,copy.file,copy.position,buffer,bytes); if(got<0) return -1;
    pthread_mutex_lock(&opened_lock); if((o=opened_of(token))) o->position=copy.position+(uint64_t)got; pthread_mutex_unlock(&opened_lock);
    return got;
}
long long fgo_boot_files_archived_seek(intptr_t token,long long offset,int whence) {
    pthread_mutex_lock(&opened_lock); archived_open *o=opened_of(token); long long r=-1;
    if(o) { fgo_archive_file_info i; fgo_archive_file(archive,o->file,&i);
        const long long base=whence==SEEK_SET ? 0 : whence==SEEK_CUR ? (long long)o->position : whence==SEEK_END ? (long long)i.size : -1;
        if(base<0 || base+offset<0) errno=EINVAL; else r=(long long)(o->position=(uint64_t)(base+offset)); }
    pthread_mutex_unlock(&opened_lock); return r;
}
int fgo_boot_files_archived_close(intptr_t token) {
    pthread_mutex_lock(&opened_lock); archived_open *o=opened_of(token); if(o) o->used=0; pthread_mutex_unlock(&opened_lock);
    return o ? 0 : -1;
}
int fgo_boot_files_fd_open(fgo_boot_files *f,const char *g,int flags,int share,int permissions,int secure,int *out) {
    if(!out){errno=EINVAL;return EINVAL;}*out=-1;
    if(!f||!g){errno=EINVAL;return EINVAL;}
    for(raw_fd *h=f->raw_fds;h;h=h->next)if(h->uncertain){errno=EBUSY;return EBUSY;}
    /* the UCRT values of the one reached call (boot_files.c): _O_WRONLY|_O_CREAT|_O_TRUNC, _SH_DENYNO, _S_IREAD|_S_IWRITE */
    if(flags!=0x301||share!=0x40||permissions!=0x180||secure!=0){errno=ENOTSUP;return ENOTSUP;}
    char p[LIMIT];if(path(f,g,1,p))return errno;
    raw_fd *h=calloc(1,sizeof *h);if(!h){errno=ENOMEM;return ENOMEM;}
    h->native=open(p,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0666);
    if(h->native<0){int e=errno;free(h);errno=e;return e;}
    h->next=f->raw_fds;f->raw_fds=h;*out=h->native;return 0;
}
int fgo_boot_files_fd_close(fgo_boot_files *f,int descriptor) {
    if(!f)return fail(EINVAL);
    raw_fd **p=&f->raw_fds;while(*p&&(*p)->native!=descriptor)p=&(*p)->next;
    if(!*p)return fail(EBADF);raw_fd *h=*p;
    if(h->uncertain)return fail(EBUSY);
    if(close(h->native)){h->uncertain=1;return -1;}
    *p=h->next;free(h);return 0;
}
int fgo_boot_files_stat(fgo_boot_files *f,const char *g,fgo_boot_file_info *out) {
    if(!out) return fail(EINVAL); char p[LIMIT]; struct stat s;
    if(path(f,g,0,p) || v_stat(p,&s)) return -1;
    /* the fields as the UCRT's _stat64 reports them (ucrt/filesystem/stat.cpp): read bit always, write bit unless read-only,
       execute bit for directories and .exe/.cmd/.bat/.com, each replicated to the group and other positions; device and
       remote device = the drive number (C: = 2); no inode, one link, no owner */
    uint32_t perm=0x100;
    if(S_ISDIR(s.st_mode)) perm|=0x40;
    else { const char *dot=strrchr(p,'.'); if(dot && (!strcasecmp(dot,".exe") || !strcasecmp(dot,".cmd") || !strcasecmp(dot,".bat") || !strcasecmp(dot,".com"))) perm|=0x40; }
    if(s.st_mode&0222) perm|=0x80;
    uint32_t mode=(S_ISDIR(s.st_mode) ? 0x4000u : 0x8000u)|perm|(perm>>3)|(perm>>6);
    *out=(fgo_boot_file_info){(uint64_t)s.st_size,s.st_atime,s.st_mtime,s.st_ctime,2,2,0,mode,1,0,0}; return 0;
}
int fgo_boot_files_mkdir(fgo_boot_files *f,const char *g) { char p[LIMIT]; return path(f,g,1,p) ? -1:mkdir(p,0777); }
int fgo_boot_files_rmdir(fgo_boot_files *f,const char *g) { char p[LIMIT]; return path(f,g,1,p) ? -1:rmdir(p); }
int fgo_boot_files_remove(fgo_boot_files *f,const char *g) {
    char p[LIMIT]; if(path(f,g,1,p)) return -1;
    if(is_dir(p)) return fail(EACCES); /* remove() of the UCRT deletes files only */
    return unlink(p);
}
static uint32_t win32_of_errno(int e) {
    return e==ENOENT ? W_ERROR_FILE_NOT_FOUND : e==ENOTDIR ? W_ERROR_PATH_NOT_FOUND : e==EEXIST || e==ENOTEMPTY ? W_ERROR_ALREADY_EXISTS :
           e==EXDEV ? W_ERROR_NOT_SAME_DEVICE : e==ENOSPC ? W_ERROR_DISK_FULL : e==EINVAL ? W_ERROR_INVALID_PARAMETER : W_ERROR_ACCESS_DENIED;
}
static void sync_directory_of(const char *p) {
    char dir[LIMIT]; snprintf(dir,sizeof dir,"%s",p); char *slash=strrchr(dir,'/'); if(!slash) return; *slash=0;
    int fd=open(*dir?dir:"/",O_RDONLY|O_DIRECTORY|O_CLOEXEC); if(fd>=0) { fsync(fd); close(fd); }
}
int fgo_boot_files_move(fgo_boot_files *f,const char *a,const char *b,uint32_t flags,uint32_t *error) {
    char pa[LIMIT],pb[LIMIT]; *error=0;
    if(!f || !a || !b || (flags&~(uint32_t)(W_MOVEFILE_REPLACE_EXISTING|W_MOVEFILE_WRITE_THROUGH))) { *error=W_ERROR_INVALID_PARAMETER; return -1; }
    if(path(f,a,1,pa) || path(f,b,1,pb)) { *error=errno==ENOENT?W_ERROR_PATH_NOT_FOUND:W_ERROR_ACCESS_DENIED; return -1; }
    if(!exists(pa)) { *error=W_ERROR_FILE_NOT_FOUND; return -1; }
    if(flags&W_MOVEFILE_WRITE_THROUGH) { int fd=open(pa,O_RDONLY|O_CLOEXEC); if(fd>=0) { fsync(fd); close(fd); } }
    int r;
    if(flags&W_MOVEFILE_REPLACE_EXISTING) {
        if(is_dir(pb)) { *error=W_ERROR_ACCESS_DENIED; return -1; } /* MoveFileEx never replaces a directory */
        r=rename(pa,pb);
    } else {
#if defined(FGO_PS4) || defined(__ANDROID__)
        /* no renameat2 on Orbis, and Android's app system-call filter may end the process on one it does not allow:
           refuse an existing target, then rename (the runtime is the only writer of its tree) */
        if(exists(pb)) { errno=EEXIST; r=-1; } else r=rename(pa,pb);
#else
        r=(int)syscall(SYS_renameat2,AT_FDCWD,pa,AT_FDCWD,pb,1u /* RENAME_NOREPLACE */);
#endif
        if(r && (errno==ENOSYS || errno==EINVAL)) { /* a file system without RENAME_NOREPLACE: link then unlink */
            if(!link(pa,pb)) r=unlink(pa); else r=-1;
        }
    }
    if(r) { *error=win32_of_errno(errno); return -1; }
    if(flags&W_MOVEFILE_WRITE_THROUGH) sync_directory_of(pb);
    return 0;
}
int fgo_boot_files_rename(fgo_boot_files *f,const char *a,const char *b) {
    char pa[LIMIT],pb[LIMIT]; if(path(f,a,1,pa) || path(f,b,1,pb)) return -1;
    if(exists(pb)) return fail(EACCES); /* the UCRT rename never replaces its target */
    return rename(pa,pb);
}
uint64_t fgo_boot_files_read(fgo_boot_file *h,void *p,uint64_t size,uint64_t count) { if(!h || !h->native || !p || size>SIZE_MAX || count>SIZE_MAX || (size && count>SIZE_MAX/size)) { errno=EINVAL; return 0; } return fread(p,(size_t)size,(size_t)count,h->native); }
uint64_t fgo_boot_files_write(fgo_boot_file *h,const void *p,uint64_t size,uint64_t count) { if(!h || !h->native || !p || size>SIZE_MAX || count>SIZE_MAX || (size && count>SIZE_MAX/size)) { errno=EINVAL; return 0; } if(!h->writable) { errno=EACCES; return 0; } return fwrite(p,(size_t)size,(size_t)count,h->native); }
int fgo_boot_files_seek(fgo_boot_file *h,int64_t off,uint32_t origin) { if(!h || !h->native || origin>2) return fail(EINVAL); return fseeko(h->native,(off_t)off,(int)origin); }
int64_t fgo_boot_files_tell(fgo_boot_file *h) { if(!h || !h->native) return fail(EINVAL); return (int64_t)ftello(h->native); }
int fgo_boot_files_flush(fgo_boot_file *h) { if(!h || !h->native) return fail(EINVAL); return fflush(h->native); }
int fgo_boot_files_close(fgo_boot_file *h) { if(!h || !h->native) return fail(EINVAL); if(h->transferred) return fail(EBUSY); fgo_boot_file **p=&h->owner->files; while(*p && *p!=h) p=&(*p)->next; if(!*p) return fail(EINVAL); *p=h->next; int r=fclose(h->native); free(h); return r; }
void *fgo_boot_files_borrow_native_file(fgo_boot_file *h) { if(!h || !h->native) { errno=EINVAL; return NULL; } return h->native; }
void *fgo_boot_files_transfer_native_file(fgo_boot_file *h) { if(!h || !h->native || h->transferred) { errno=EINVAL; return NULL; } h->transferred=1; return h->native; }
int fgo_boot_files_native_closed(fgo_boot_file *h) { if(!h || !h->native || !h->transferred) return fail(EINVAL); fgo_boot_file **p=&h->owner->files; while(*p && *p!=h) p=&(*p)->next; if(!*p) return fail(EINVAL); *p=h->next; h->native=NULL; free(h); return 0; }
fgo_boot_file *fgo_boot_files_lookup_native_file(fgo_boot_files *f,const void *p) { if(f) for(fgo_boot_file *h=f->files;h;h=h->next) if(h->native==p) return h; errno=EBADF; return NULL; }
/* the next directory entry matching the mask (the Windows wildcard rules of _findfirst: '*' and '?', case-insensitive;
   "*.*" matches every name). 0 found, 1 skipped, -1 none left. */
static int entry(fgo_boot_find *h,fgo_boot_file_entry *out) {
    for(;;) {
        errno=0; const char *name=v_readdir(h->native);
        if(!name) return fail(errno?errno:ENOENT);
        if(!strcmp(name,".") || !strcmp(name,"..")) continue;
        if(strcmp(h->mask,"*.*") && fnmatch(h->mask,name,FNM_CASEFOLD|FNM_NOESCAPE)) continue;
        if(strlen(name)>=sizeof out->name) continue;
        char child[LIMIT]; if(strlen(h->directory)+strlen(name)+2>=LIMIT) continue;
        strcpy(child,h->directory); if(*child) strcat(child,"/"); strcat(child,name);
        char p[LIMIT]; if(host(h->owner,h->root,child,p,0)) continue; /* a denied name or a link is not listed */
        struct stat st; if(v_stat(p,&st)) continue;
        memset(out,0,sizeof *out); strcpy(out->name,name); out->bytes=S_ISDIR(st.st_mode)?0:(uint64_t)st.st_size;
        out->attributes=S_ISDIR(st.st_mode) ? 0x10 /* _A_SUBDIR */ : 0x20 /* _A_ARCH */;
        if(!(st.st_mode&0222)) out->attributes|=0x01; /* _A_RDONLY */
        out->created_seconds=st.st_ctime; out->accessed_seconds=st.st_atime; out->modified_seconds=st.st_mtime; return 0;
    }
}
int fgo_boot_files_find_next(fgo_boot_find *h,fgo_boot_file_entry *out) { if(!h || !out) return fail(EINVAL); return entry(h,out); }
fgo_boot_find *fgo_boot_files_find_first(fgo_boot_files *f,const char *pattern,fgo_boot_file_entry *out) {
    if(!f || !pattern || !out || strlen(pattern)>=LIMIT) { errno=EINVAL; return NULL; }
    char dir[LIMIT],rel[LIMIT]; strcpy(dir,pattern); char *a=strrchr(dir,'/'),*b=strrchr(dir,'\\'),*cut=a; if(b && (!cut || b>cut)) cut=b;
    const char *mask="*"; if(cut) { *cut=0; mask=cut+1; } else { mask=pattern; *dir=0; }
    if(!*mask || strchr(mask,':') || strchr(mask,'\\') || strchr(mask,'/')) { errno=EACCES; return NULL; }
    uint32_t root; char p[LIMIT]; if(fgo_boot_files_resolve(f,dir,0,&root,rel,sizeof rel) || host(f,root,rel,p,0)) return NULL;
    fgo_boot_find *h=calloc(1,sizeof *h); if(!h) return NULL;
    h->owner=f; h->root=root; strcpy(h->directory,rel); strcpy(h->host_directory,p); snprintf(h->mask,sizeof h->mask,"%s",mask);
    h->native=v_opendir(p); if(!h->native) { int e=errno; free(h); errno=e==ENOTDIR?ENOENT:e; return NULL; }
    h->next=f->finds; f->finds=h;
    if(entry(h,out)) { int saved=errno; fgo_boot_files_find_close(h); errno=saved; return NULL; } return h;
}
int fgo_boot_files_find_close(fgo_boot_find *h) { if(!h) return fail(EINVAL); fgo_boot_find **p=&h->owner->finds; while(*p && *p!=h) p=&(*p)->next; if(!*p) return fail(EINVAL); *p=h->next; int r=v_closedir(h->native); free(h); return r; }
int fgo_boot_files_app_directory(fgo_boot_files *f,char *out,uint64_t cap,uint64_t *required) {
    if(!f || !required || cap>INT_MAX) return fail(EINVAL);
    size_t n=strlen(f->alias)+1; *required=(uint64_t)n;
    if(!out || cap<(uint64_t)n) return fail(ERANGE);
    memcpy(out,f->alias,n); return 0;
}
int fgo_boot_files_destroy(fgo_boot_files *f) { if(!f) return fail(EINVAL); for(fgo_boot_file *h=f->files;h;h=h->next) if(h->transferred) return fail(EBUSY); for(raw_fd *h=f->raw_fds;h;h=h->next)if(h->uncertain)return fail(EBUSY); while(f->raw_fds)if(fgo_boot_files_fd_close(f,f->raw_fds->native))return -1; int result=0,saved=0; while(f->files) if(fgo_boot_files_close(f->files)) { result=-1;saved=errno; } while(f->finds) if(fgo_boot_files_find_close(f->finds)) { result=-1;saved=errno; } if(result) { errno=saved; return result; } free(f->kept); free(f); return 0; }
