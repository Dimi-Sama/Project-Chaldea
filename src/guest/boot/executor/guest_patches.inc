/* The C++ version of guest_patches.h; without the Rust library (src/runtime-rs/src/guest/patches.rs), and in
   tests/patches_compare. Included in whole_boot.cpp. */
#include "guest_patches.h"
#include "../../../runtime/language_pack.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
static void patches_log(const fgo_patches_host &host,const char *format,...){char text[4096];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
/* Language packs (src/runtime/language_pack.h): the selected pack's text inside ago.exe, applied to this runner's
   mapped copy of the image once, before any guest code runs, and only where the bytes at an entry's file offset are exactly
   its original text (the pack belongs to this build) and the translation fits in them. The image file is never written. */
static void portable_language_apply(const fgo_patches_host &host,const char *pack,const char *range){
    if(!pack||!*pack)return;
    std::string path=std::string(pack)+"/executable-text.json";
    FILE *f=fopen(path.c_str(),"rb");if(!f){patches_log(host,"portable.language executable text: \"%s\" not found: the image keeps its own text (rom/ files of the pack are still served)",path.c_str());return;}
    std::vector<char> text;char buf[65536];size_t n;while((n=fread(buf,1,sizeof buf,f))>0&&text.size()<(64u<<20))text.insert(text.end(),buf,buf+n);fclose(f);
    fgo_lang_strings strings;
    if(fgo_lang_strings_parse(text.data(),text.size(),&strings)){patches_log(host,"portable.language executable text: \"%s\" is not a valid string list: the image keeps its own text",path.c_str());return;}
    {   /* Diagnostic: FGO_LANGUAGE_EXE_RANGE=lo-hi applies only the entries with index in [lo, hi). */
        unsigned lo=0,hi=0;
        if(range&&sscanf(range,"%u-%u",&lo,&hi)==2&&lo<hi){unsigned k=0;
            for(unsigned i=lo;i<hi&&i<strings.count;++i)strings.items[k++]=strings.items[i];
            patches_log(host,"portable.language DIAGNOSTIC executable text limited to entries %u..%u (%u entries)",lo,hi,k);strings.count=k;}
    }
    uint8_t *image=(uint8_t*)host.image;uint64_t first=0,end=0;
    fgo_lang_strings_span(&strings,image,host.image_bytes,&first,&end);
    fgo_lang_apply_stats st={};uint32_t old=0;
    if(end>first&&host.open((uint64_t)(image+first),end-first,&old)){
        fgo_lang_strings_apply(&strings,image,host.image_bytes,&st);
        host.close((uint64_t)(image+first),end-first,old);
    }
    patches_log(host,"portable.language executable text: %u entries: %u applied, %u unchanged, %u not matching this build, %u longer than the original, %u outside the image, %u for other files",
          strings.count,st.applied,st.unchanged,st.mismatched,st.too_long,st.outside,st.other_file);
    fgo_lang_strings_free(&strings);
}
/* PC Rebirth wording: arcade labels the PC game has no use for, replaced in this runner's
   mapped copy of the image as the language packs are (same rule: only where the bytes are exactly the original text, never
   longer, the image file is never written), and only in the PC front end's mode. Each entry names the image's own users:
   - "FREE PLAY" (0x1398090): the credit line of the session GP display (0x7cff30, GpInfo state 7, "p_credit_ct") and of
     the attract (0xa64460); its only users are these two credit displays. A PC session has no credit: the label is blank
     (spaces, so a length the code took from the literal still finds characters). */
static void portable_pc_wording_apply(const fgo_patches_host &host){
    static const struct{uint32_t rva;const char *original;const char *pc;}words[]={{0x1398090,"FREE PLAY","         "}};
    uint8_t *image=(uint8_t*)host.image;unsigned applied=0,kept=0;
    for(auto &w:words){
        const size_t n=strlen(w.original);
        if(strlen(w.pc)>n||w.rva+n+1>host.image_bytes||memcmp(image+w.rva,w.original,n+1)){++kept;continue;}
        uint32_t old=0;if(!host.open((uint64_t)(image+w.rva),n+1,&old)){++kept;continue;}
        memset(image+w.rva,' ',n);memcpy(image+w.rva,w.pc,strlen(w.pc));
        host.close((uint64_t)(image+w.rva),n+1,old);++applied;
    }
    patches_log(host,"portable.pc_wording: %u arcade label(s) replaced, %u left as they are (not this build's text)",applied,kept);
}
/* PC Rebirth V0.3.2 native resolutions. The game knows its display size only
   through its display-mode table 0x1315ee0 (18 entries {display w, h, aspect class, x/y offset, content w, h}; the
   largest is 2560x1440, entry 17 = -wqhd). 0x2830b0 copies the selected entry into the display record 0x1c15a70 and the
   content record 0x1c15a8c; the renderer 0xc0e010 sizes every full-size target from the content size; the 2D layout
   converts its authored 1920x1080 coordinates (entry 16) into the current mode through 0x282f40 / 0x282cf0 / 0x282e30,
   which read the table by index and treat the custom index 18 as scale 1 (so a custom size would leave the UI at 1080p
   pixels). A 3840x2160 output therefore keeps the index of a real 16:9 mode: entry 17 is given 3840x2160 (same class 3,
   no offset) in this runner's mapped copy of the image, only where its bytes are the original 2560x1440 entry; the game
   then runs its own wqhd path with every size derived from 3840x2160. The image file is never written. */
static void portable_display_mode_apply(const fgo_patches_host &host,uint32_t render_w,uint32_t render_h){
    if(render_w!=3840||render_h!=2160)return;
    static const int32_t original[7]={2560,1440,3,0,0,2560,1440},uhd[7]={3840,2160,3,0,0,3840,2160};
    uint8_t *entry=(uint8_t*)host.image+0x1315ee0+17*0x1c;uint32_t old=0;
    if(memcmp(entry,original,sizeof original)){patches_log(host,"portable.display_mode: table entry 17 is not this build's 2560x1440 entry: 3840x2160 not applied");return;}
    if(!host.open((uint64_t)(entry),sizeof uhd,&old)){patches_log(host,"portable.display_mode: table entry 17 not writable: 3840x2160 not applied");return;}
    memcpy(entry,uhd,sizeof uhd);host.close((uint64_t)(entry),sizeof uhd,old);
    patches_log(host,"portable.display_mode: mode 17 (-wqhd) sized 3840x2160 (display and content, 16:9 class 3) in the mapped image");
}
extern "C" {
void fgo_patches_language(const fgo_patches_host *h,const char *pack,const char *range){if(h)portable_language_apply(*h,pack,range);}
void fgo_patches_wording(const fgo_patches_host *h){if(h)portable_pc_wording_apply(*h);}
void fgo_patches_display(const fgo_patches_host *h,uint32_t width,uint32_t height){if(h)portable_display_mode_apply(*h,width,height);}
}
