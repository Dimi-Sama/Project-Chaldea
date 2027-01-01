/* The C++ version of guest_windows.h; without the Rust library (src/runtime-rs/src/guest/windows.rs), and in
   tests/windows_compare. Included in whole_boot.cpp. It holds no function-entry hooks: it only calls the image's functions. This
   directory is outside the scan of scripts/recomp/entry_watch.py, so those functions keep the entry fast path. */
#include "guest_windows.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <initializer_list>
#include <string>
#include "master_create.h"
#ifndef M32
#define M16(a) (*(uint16_t *)(uintptr_t)(a))
#define M32(a) (*(uint32_t *)(uintptr_t)(a))
#define M64(a) (*(u64 *)(uintptr_t)(a))
#endif
/* PC Rebirth V0.2.5: PC screens built as original am2d scenes. No function-entry hooks live
 * in this directory (src/guest/boot/pcui): it is outside scripts/recomp/entry_watch.py's scan, so the UI functions it calls
 * keep the entry fast path.
 *
 * am2d is the image's own retained 2D UI framework (src/am2d in the original source tree): a tree of reference-counted
 * nodes, each with a sorted list of components (Transform 0, AETransform 1, AEMask 5, SpriteReplacer 6, AEImage 8,
 * AERaycastTargetTracker 9, AEStatefulImage 10, Text 11, RaycastTarget 12), and one scene (0x1bf7b70) of 32 draw layers
 * that holds the root nodes. Am2dTask draws the scene every frame in the game's 2D pass; AE images play layers of AET
 * scenes (the After Effects layouts in rom/aet, with their sprites from rom/sprite) with the original animations.
 * Three original windows are built on it: the game option window (0x3d0e80), the quest failed window (0x730020) and the
 * info window dialogs (0x8139e0).
 *
 * This file is only a binding: every node, component, animation, text and touch target below is created, drawn, animated
 * and hit-tested by the image's own am2d code, called in the same order with the same arguments the original window
 * builders use (each wrapper names the function and the builder it follows). Guest memory is native host memory, so the
 * handles live in this file's structures. Main guest thread only (the per-pass input seam and the shutdown entry). */
struct fgo_windows {
fgo_windows_host host;
explicit fgo_windows(const fgo_windows_host &h):host(h){}
void log(const char *format,...){char text[2600];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
fgo_overlay *overlay()const{return *host.overlay;}
fgo_frontend *frontend()const{return *host.frontend;}
/* FGO_PC_UI: unset or "am2d" = the game's own windows (default), "overlay" = the front end's own layer (development
   fallback), "poc" / "gallery" = QA recipes */
static int portable_pc_ui_mode(){const char *e=getenv("FGO_PC_UI");return !e||!*e||!strcmp(e,"am2d")?1:!strcmp(e,"gallery")?3:!strcmp(e,"poc")?2:0;}
/* A guest call with up to eight integer arguments and an optional float in XMM<xreg> (default 3: the fourth argument of a
   float-taking function). All registers come back as they were. */
u64 call(void *s,u64 rva,std::initializer_list<u64> list,const float *xmm=nullptr,int xreg=3){return host.call(s,rva,(const uint64_t*)list.begin(),(uint32_t)list.size(),xmm,(uint32_t)xreg);}
static u64 A(const void *p){return (u64)(uintptr_t)p;}
/* the image's string views: {begin, end} */
struct Sv{const char *b,*e;};
static Sv sv(const char *z){return Sv{z,z+strlen(z)};}

/* An AET layout with its sprite set (8 bytes: sprite set id +0, AET set id +4), as the option window holds them
   (0x3cee10: constructed with 0x179720, loaded by name with 0x17c060, ready when 0x17b620 says so, released with 0x1797a0). */
struct alignas(8) Layout{u8 raw[8]={};bool made=false;};
void layout_load(void *s,Layout &l,const char *name){Sv n=sv(name);call(s,0x179720,{A(l.raw)});l.made=true;call(s,0x17c060,{A(l.raw),A(&n)});}
bool layout_ready(void *s,Layout &l){return l.made&&(call(s,0x17b620,{A(l.raw)})&0xff)!=0;}
void layout_free(void *s,Layout &l){if(l.made)call(s,0x1797a0,{A(l.raw)});l.made=false;memset(l.raw,0,sizeof l.raw);}
/* One of its scenes (8 bytes {set, scene}; 0x17c170 on the AET half; released with 0x179760) */
struct alignas(8) Scene{u8 raw[8]={};bool made=false;};
void scene_of(void *s,Layout &l,Scene &out,u32 index){call(s,0x17c170,{A(l.raw+4),A(out.raw),index});out.made=true;}
void scene_free(void *s,Scene &sc){if(sc.made)call(s,0x179760,{A(sc.raw)});sc.made=false;}

/* handles: one pointer each, reference counted by the image (+0 of the object) */
struct alignas(8) H{u64 v=0;};
void node_root(void *s,H &n){call(s,0x229a60,{A(&n)});}                       /* Node::create (0x3d0e80 "win_root") */
/* create + attach (0x228160). The attach (0x2281f0) stores into the parent's child array without a bound check, so the
   original builders reserve it first (0x22f620); this does the same when the array is full (count +0x18, capacity +0x1a). */
void node_child(void *s,H &parent,H &child){
    child.v=0;if(!parent.v)return;
    const u32 count=M16(parent.v+0x18),cap=M16(parent.v+0x1a);
    if(count>=cap||!M64(parent.v+0x10))call(s,0x22f620,{A(&parent),count+1});
    call(s,0x228160,{A(&parent),A(&child)});}
void node_name(void *s,H &n,const char *name){Sv v=sv(name);call(s,0x22fa90,{A(&n),A(&v)});}
void node_reserve(void *s,H &n,u32 children){call(s,0x22f620,{A(&n),children});}
void node_visible(void *s,H &n,bool on){call(s,0x22f6f0,{A(&n),on?1u:0u});}
void node_release(void *s,H &n){if(n.v)call(s,0x226cc0,{A(&n)});n.v=0;}
/* remove from the parent (0x230660, as the option window's teardown 0x3d0c00 does): the parent's reference comes back as a
   handle and is released, so the node goes once the caller's own handle is released too */
void node_detach(void *s,H &n){if(!n.v||!M64(n.v+8))return;H parent_ref;call(s,0x230660,{A(&n),A(&parent_ref)});node_release(s,parent_ref);}
/* the scene: layer index for (group, priority) like the info window's (2, 0x18 / 0x20); add / remove a root node */
u32 scene_layer(void *s,u32 group,u32 priority){return (u32)call(s,0x22b320,{group,priority});}
void scene_add(void *s,H &root,u32 layer){call(s,0x2288e0,{A(&root),layer});}
void scene_remove(void *s,H &root){if(root.v)call(s,0x22f020,{A(&root)});}
/* a TransformComponent (type 0; 0x3cdef0 as on the option window's root): a 3x4 matrix at +0x28, translation +0x34 / +0x44 */
void add_transform(void *s,H &node,H &out){out.v=0;call(s,0x3cdef0,{A(&node),A(&out)});}
void transform_move(H &tr,float x,float y){if(!tr.v)return;memcpy((void*)(uintptr_t)(tr.v+0x34),&x,4);memcpy((void*)(uintptr_t)(tr.v+0x44),&y,4);}
void transform_release(void *s,H &tr){if(tr.v)call(s,0x226e80,{A(&tr)});tr.v=0;}
/* an AEStatefulImageComponent (type 10, 0x222670) playing layer <name><state suffix> of an AET scene (0x22c870):
   states 0 _in, 1 _none, 2 _loop, 3 _on, 4 _off, 5 _act, 6 _out (0x230230's table); 0x22d930 = the state's animation ended */
enum{ST_IN=0,ST_NONE=1,ST_LOOP=2,ST_ON=3,ST_OFF=4,ST_ACT=5,ST_OUT=6};
void add_image(void *s,H &node,H &out){out.v=0;call(s,0x222670,{A(&node),A(&out)});}
void image_bind(void *s,H &img,Scene &sc,const char *layer,u32 state,bool loop){
    Sv v=sv(layer);alignas(16) u8 spec[16]={};call(s,0x22c870,{A(&img),A(sc.raw),A(&v),A(spec),state,loop?1u:0u});}
void image_state(void *s,H &img,u32 state){if(img.v)call(s,0x230230,{A(&img),state});}
u32 image_get_state(H &img){return img.v?(u32)M32(img.v+0x60):~0u;}
/* the state's animation ended: 0x22d930 on its AE image handle (as 0x3d0650 asks 0x22d930(0x22b4a0(window)))*/
bool image_done(void *s,H &img){return img.v&&(call(s,0x22d930,{img.v+0x50})&1)!=0;}
u64 image_ae(H &img){return img.v?img.v+0x50:0;}   /* 0x22b4a0: the address of its AE image handle */
bool image_decided(void *s,H &img){   /* its touch target's flags (0x230210, 0xdd1a00): bit 1 = decided (released on it) */
    if(!img.v||!M64(img.v+0x58))return false;return (call(s,0xdd1a00,{call(s,0x230210,{A(&img)})})&2)!=0;}
void image_release(void *s,H &img){if(img.v)call(s,0x226a40,{A(&img)});img.v=0;}
/* an AETransformComponent (type 1, 0x2227e0) following placeholder layer <name> of an AE image (0x22c9f0) */
void add_follow(void *s,H &node,H &out,u64 ae_image,const char *placeholder){
    out.v=0;call(s,0x2227e0,{A(&node),A(&out)});Sv v=sv(placeholder);call(s,0x22c9f0,{A(&out),ae_image,A(&v),1});}
void follow_release(void *s,H &f){if(f.v)call(s,0x226a60,{A(&f)});f.v=0;}
/* a TextComponent (type 11, 0x3cdd80) as the option window's withdraw title (0x3d0060): font 0x22f7c0 (id, width, height,
   style), 0x22fb80 (its 0x10024), drawing style 0x22fb50, text 0x22fd90 (UTF-8, copied) */
/* +0x48's low four bits (0x22fb50) are the drawing style: 1 = outlined as the original titles (0 = plain); +0x5c (0x22fb80)
   the layout flags, 0x10024 as the original title (centred on the node); `flags` overrides them (section 11.3) */
void add_text(void *s,H &node,H &out,u32 size,const char *utf8,u32 align=0,u32 flags=0x10024){
    out.v=0;call(s,0x3cdd80,{A(&node),A(&out)});
    call(s,0x22f7c0,{A(&out),0,size,size,2});call(s,0x22fb80,{A(&out),flags});call(s,0x22fb50,{A(&out),align});
    Sv v=sv(utf8);call(s,0x22fd90,{A(&out),A(&v)});}
void text_set(void *s,H &t,const char *utf8){if(!t.v)return;Sv v=sv(utf8);call(s,0x22fd90,{A(&t),A(&v)});}
void text_release(void *s,H &t){if(t.v)call(s,0x226e40,{A(&t)});t.v=0;}
/* the touch-area instance a window's buttons are hit-tested with (0x225c20 + 0x22bff0 on the window's scene, as 0x3d0060) */
struct alignas(16) Hit{u8 raw[32]={};bool made=false;};
void hit_make(void *s,Hit &h,Scene &sc){
    call(s,0x225c20,{A(h.raw)});Sv v=sv("");const float zero=0.0f;call(s,0x22bff0,{A(h.raw),A(sc.raw),A(&v),0,1,1},&zero);h.made=true;}
void hit_free(void *s,Hit &h){if(h.made)call(s,0x2269d0,{A(h.raw)});h.made=false;}
/* a button (0x2282d0, as 0x3cf460 calls it): a child of the AE image's node at placeholder <place>, playing layer <name>
   from state 4 (_off), hit-tested through `hit` */
void button(void *s,H &out,u64 ae_image,Scene &sc,const char *name,const char *place,Hit *hit){
    Sv n=sv(name),pl=sv(place);out.v=0;call(s,0x2282d0,{A(&out),ae_image,A(sc.raw),A(&n),A(&pl),hit&&hit->made?A(hit->raw):0,4});}
u64 image_node(H &img){return img.v?(u64)M64(img.v+0x18):0;}   /* the node a component belongs to (+0x18) */
/* the scale of a TransformComponent's 3x4 matrix (+0x28 m00, +0x3c m11) */
void transform_scale(H &tr,float sx,float sy){if(!tr.v)return;memcpy((void*)(uintptr_t)(tr.v+0x28),&sx,4);memcpy((void*)(uintptr_t)(tr.v+0x3c),&sy,4);}
/* the window base sprite, as every original window sets it (0x3d0060 "KEY_WIN_win_base_01.pic", 0x3d0e80 "SEL_CMN_win_bg.pic"
   and "GAM_OPTION_win_base_01" in slices): a SpriteReplacer (0x3cdc10) and its companion component (0x2231e0) on the image's
   node, given the AE image (0x225b70 copy of 0x22b4a0) and the sprite name (0x22c640; slices / last flags as there), then the
   three local handles are released (0x226960, 0x226dd0, 0x226a20) as the builders do: the node keeps the components */
void image_base(void *s,H &node,H &img,const char *sprite,bool slices,bool last){
    if(!node.v||!img.v)return;H rep,comp,ae;call(s,0x3cdc10,{A(&node),A(&rep)});call(s,0x2231e0,{A(&node),A(&comp)});
    call(s,0x225b70,{A(&ae),image_ae(img)});Sv v=sv(sprite);call(s,0x22c640,{A(&rep),A(&comp),A(&ae),A(&v),slices?1u:0u,last?1u:0u});
    call(s,0x226960,{A(&ae)});call(s,0x226dd0,{A(&comp)});call(s,0x226a20,{A(&rep)});}
/* an image's touch blocking (0x22f780: its raycast target +0x70 bit 1, as the option window sets on its dimmer) */
void image_block(void *s,H &img,bool on){if(img.v&&M64(img.v+0x58))call(s,0x22f780,{A(&img),on?1u:0u});}
/* a sound effect by cue name, as the option window plays its cues (0x3d1ba0 -> 0xd327e0(name, volume in XMM1, 0)) */
void play_cue(void *s,const char *cue,float volume=1.0f){call(s,0xd327e0,{A(cue),0,0},&volume,1);}
/* ---- PC screens as original am2d scenes (pc_ui_am2d.h)
   By default (FGO_PC_UI unset or am2d) the PC front end's screens (pc_frontend.h fgo_frontend_view) are drawn by the game itself as am2d windows,
   built like the option window's withdraw confirmation (0x3d0060): the SEL_CMN dimming background (win_bg), the KEY_WIN window
   (win) with its title text on p_win_title_c, the screen's text and list rows on p_win_main_c, and the original buttons of
   the right meaning (OK, Cancel, Continue, Delete, Proceed from KEY_WIN; Back and Exit from SEL_MAIN_MENU, as the English
   language pack shows them) on p_btn_left_c / p_btn_center_c / p_btn_right_c. A dialog is a second window above it.
   The front end keeps all logic and keyboard / gamepad input; the focus is shown the game's way (a focused button plays its
   _on state, a focused row is drawn in gold), a pointer press is hit-tested here on the drawn rows and buttons (in the game's
   1920 x 1080 space) and handed back with fgo_frontend_view_pointer. Windows open with their _in animation and close with
   _out; every node is released when a window closes, and the layouts once a session runs. The name step's on-screen keyboard
   stays the front end's own layer (fgo_frontend_view.native = 0). FGO_PC_UI=poc opens one test dialog instead. */
/* text colours (TextComponent +0x4c, alpha in the top byte; bytes R, G, B in memory) */
enum : u32 {C_RED=0xff8296ffu,C_INK=0xff6a3a20u,C_TEXT=0xffffffffu,C_GOLD=0xff50c8f0u,C_DIM=0xffd0d0d0u,C_OFF=0xff606060u,C_GOLD_DIM=0xff8ad8f0u};
/* the light outline is for dark text on a picture; around light text it runs into the letters */
void text_colour(void *s,H &t,u32 argb,float opacity=1.0f){if(!t.v)return;call(s,0x22fb50,{A(&t),argb==C_INK?1u:0u});M32(t.v+0x4c)=argb;memcpy((void*)(uintptr_t)(t.v+0x54),&opacity,4);}
/* the node's world matrix (0x2314b0, as TextComponent's draw reads it): translation [3], [7] */
bool node_world(void *s,H &n,float *x,float *y){if(!n.v)return false;const u64 m=call(s,0x2314b0,{n.v});if(!m)return false;
    memcpy(x,(void*)(uintptr_t)(m+12),4);memcpy(y,(void*)(uintptr_t)(m+28),4);return true;}
/* word wrap at `cols` characters (UTF-8 aware: continuation bytes do not count), keeping the text's own line breaks */
void wrap(const char *in,char *out,size_t bytes,int cols){
    size_t o=0;int col=0;const char *p=in;
    while(*p&&o+4<bytes){
        if(*p=='\n'){out[o++]='\n';col=0;++p;continue;}
        const char *w=p;int chars=0;while(*w&&*w!=' '&&*w!='\n'){if(((unsigned char)*w&0xc0)!=0x80)++chars;++w;}
        if(col&&col+chars>cols){out[o++]='\n';col=0;}
        while(p<w&&o+1<bytes)out[o++]=*p++;col+=chars;
        if(*p==' '){if(col&&col<cols&&o+1<bytes){out[o++]=' ';++col;}++p;}
    }
    out[o]=0;
}
struct PcWin{
    int stage=0;   /* 0 closed, 1 opening (_in), 2 shown, 3 closing (_out) */
    H root,root_tr,bg_node,bg,win_node,win,title_node,title_f,title_t;
    H content,content_f,btns,body_node,body_tr,body_t,hint_node,hint_tr,hint_t,note_node,note_tr,note_t;
    struct Row{H node,tr,t,dn,dtr,dt,img;float y=0,h=0;u32 state=0;} row[FGO_VIEW_ROWS];int rows=0;
    struct Btn{H node,tr,b,tn,ttr,t;int kind=-1;u32 state=0;bool text=false;} btn[FGO_VIEW_BUTTONS];int buttons=0;
    H btns_f,back_node,back,frame_node,frame_tr,frame_img;   /* frame: the game's selection frame (KEY_WIN btn_sel) on the focused row */
    u32 layer=0,stage_pass=0;std::string shape;bool framed=false;   /* what the content was built from: rebuilt when it changes */
    const char *name="pcr_window";
};
struct PcUi{
    Layout cmn,key,menu,gender,opt;Scene cmn_scene,key_scene,menu_scene,gender_scene,opt_scene;bool loading=false,ready=false;u32 load_pass=0;
    PcWin screen,dialog;fgo_frontend_view view{};bool external=false;
    bool down=false;float down_x=0,down_y=0;   /* a pointer press waiting for the seam (game coordinates) */
    unsigned built=0,released=0,rebuilt=0,pointer_actions=0;bool poc_done=false;
    int cue=0;unsigned cues=0;   /* the pending UI cue (fgo_ui_event, the most important of this pass) and the cues played */
};
PcUi portable_pcui;
bool portable_pc_ui_active(void){auto &u=portable_pcui;return u.screen.stage!=0||u.dialog.stage!=0;}
/* The original button of a label (PC Rebirth V0.2.6): the button art is baked (no
   blank KEY_WIN button exists), so a label is drawn by the original button whose English art says exactly that word, from
   KEY_WIN (0), SEL_MAIN_MENU (1) or GAM_OPTION (2). A label without such art (another language's text, a new action)
   becomes a text button: the game's own selection frame (KEY_WIN btn_sel) with the label in the game's font. The table is
   the English language pack's wording, checked in the gallery captures of section 11.2. */
struct PcArt{const char *label;int set;const char *layer;};
static constexpr PcArt portable_pc_ui_arts[]={
    {"OK",0,"btn_ok"},{"Cancel",0,"btn_cancel_yes"},{"Back",1,"btn_back"},{"Delete",0,"btn_delete"},{"Continue",0,"btn_continue"},
    {"Start",0,"btn_start"},{"Yes",0,"btn_yes"},{"Confirm",0,"btn_deside"},{"Next",0,"btn_next"},{"Proceed",0,"btn_go"},
    {"Complete",0,"btn_fix"},{"Change",0,"btn_change"},{"Do It",0,"btn_do"},{"Skip",0,"btn_skip"},{"Later",0,"btn_later"},
    {"Reset to Default",2,"btn_default"}};
bool portable_pc_ui_button_art(const char *label,int *set,const char **layer){
    const bool english=[]{const char *e=getenv("FGO_LANGUAGE");return !e||strcmp(e,"ja");}();
    if(english)for(const auto &a:portable_pc_ui_arts)if(!strcmp(a.label,label)){*set=a.set;*layer=a.layer;return true;}
    *set=0;*layer="btn_sel";return false;
}
/* ---- the name step: the field, its help line, the keyboard's pages, keys and actions, all in the game's font.
   Built once per keyboard page; the field, the count and the help are updated in place, the focus is a colour. */
struct PcName{
    struct Cell{H n,tr,t;u32 colour=0;};
    Cell field,count,help,tab[FGO_OSK_PAGES],key[FGO_OSK_MAX_ROWS*FGO_OSK_COLUMNS],act[4];
    int page=-1,rows=0,keys=0;std::string field_text,count_text,help_text,act_text[4];bool built=false;
};
PcName portable_pcui_name;
static constexpr float NAME_KEY_X0=-405.0f,NAME_KEY_DX=90.0f,NAME_KEY_Y0=-104.0f,NAME_KEY_DY=37.0f,NAME_ACT_DX=230.0f;
float portable_pc_ui_name_act_y(int rows){return NAME_KEY_Y0+(float)rows*NAME_KEY_DY+12.0f;}
void portable_pc_ui_name_cell(void *s,H &parent,PcName::Cell &c,float x,float y,u32 size,const char *text){
    node_child(s,parent,c.n);node_name(s,c.n,"pcr_name");add_transform(s,c.n,c.tr);transform_move(c.tr,x,y);add_text(s,c.n,c.t,size,text);c.colour=0;}
void portable_pc_ui_name_colour(void *s,PcName::Cell &c,u32 colour,float opacity=1.0f){if(c.t.v&&c.colour!=colour){text_colour(s,c.t,colour,opacity);c.colour=colour;}}
/* turned: another page comes in the same window, so the cells have to leave it (else they stay drawn under the new ones) */
void portable_pc_ui_name_release(void *s,bool turned=false){
    auto &n=portable_pcui_name;if(!n.built)return;
    auto drop=[&](PcName::Cell &c){text_release(s,c.t);transform_release(s,c.tr);if(turned)node_detach(s,c.n);node_release(s,c.n);};
    drop(n.field);drop(n.count);drop(n.help);for(auto &c:n.tab)drop(c);for(int i=0;i<n.keys;++i)drop(n.key[i]);for(auto &c:n.act)drop(c);
    n.keys=0;n.page=-1;n.built=false;n.field_text.clear();n.count_text.clear();n.help_text.clear();for(auto &t:n.act_text)t.clear();
}
void portable_pc_ui_name(void *s,PcWin &w,const fgo_frontend_view &v){
    auto &n=portable_pcui_name;
    if(!n.built||n.page!=v.osk_page){
        portable_pc_ui_name_release(s,true);
        node_reserve(s,w.content,(u32)(8+FGO_OSK_PAGES+FGO_OSK_MAX_ROWS*FGO_OSK_COLUMNS));
        portable_pc_ui_name_cell(s,w.content,n.field,0.0f,-246.0f,0x26,"");
        portable_pc_ui_name_cell(s,w.content,n.count,470.0f,-246.0f,0x18,"");
        portable_pc_ui_name_cell(s,w.content,n.help,0.0f,-202.0f,0x16,"");
        for(int pg=0;pg<FGO_OSK_PAGES;++pg)portable_pc_ui_name_cell(s,w.content,n.tab[pg],-345.0f+230.0f*(float)pg,-158.0f,0x1a,fgo_osk_page_name(pg));
        n.rows=v.osk_rows;n.keys=0;
        for(int r=0;r<n.rows;++r)for(int c=0;c<FGO_OSK_COLUMNS;++c){
            const uint32_t cp=fgo_osk_cell(v.osk_page,r,c);char t[5]={0};if(cp)fgo_utf8_put(cp,t);
            portable_pc_ui_name_cell(s,w.content,n.key[r*FGO_OSK_COLUMNS+c],NAME_KEY_X0+NAME_KEY_DX*(float)c,NAME_KEY_Y0+NAME_KEY_DY*(float)r,0x1c,t);++n.keys;}
        for(int a=0;a<4;++a)portable_pc_ui_name_cell(s,w.content,n.act[a],-345.0f+NAME_ACT_DX*(float)a,portable_pc_ui_name_act_y(n.rows),0x1c,"");
        n.page=v.osk_page;n.built=true;
    }
    /* the field with its caret, the count, the help or the refusal */
    std::string field;if(v.name[0]){field=v.name_before;if(v.field_focused)field+="|";field+=v.name+strlen(v.name_before);}
    else field=v.field_focused?"|":"Your Master's name";
    if(field!=n.field_text){text_set(s,n.field.t,field.c_str());n.field_text=field;}
    portable_pc_ui_name_colour(s,n.field,!v.name[0]&&!v.field_focused?C_OFF:v.field_focused?C_GOLD:C_TEXT);
    char count[24];snprintf(count,sizeof count,"%d / %d",v.name_chars,FGO_MASTER_NAME_MAX_CHARS);
    if(n.count_text!=count){text_set(s,n.count.t,count);n.count_text=count;}
    if(n.help_text!=v.name_help){text_set(s,n.help.t,v.name_help);n.help_text=v.name_help;}
    portable_pc_ui_name_colour(s,n.help,v.problem?C_RED:v.checking?C_GOLD:C_DIM);
    for(int pg=0;pg<FGO_OSK_PAGES;++pg)portable_pc_ui_name_colour(s,n.tab[pg],pg==v.osk_page?C_GOLD:C_DIM,pg==v.osk_page?1.0f:0.7f);
    for(int i=0;i<n.keys;++i)portable_pc_ui_name_colour(s,n.key[i],v.osk_row==i/FGO_OSK_COLUMNS&&v.osk_col==i%FGO_OSK_COLUMNS?C_GOLD:C_TEXT);
    for(int a=0;a<4;++a){if(n.act_text[a]!=v.osk_action[a]){text_set(s,n.act[a].t,v.osk_action[a]);n.act_text[a]=v.osk_action[a];}
        portable_pc_ui_name_colour(s,n.act[a],v.osk_row==v.osk_rows&&v.osk_col==a?C_GOLD:C_TEXT);}
}
/* a pointer press on the name step (content-relative positions of portable_pc_ui_name) */
bool portable_pc_ui_name_hit(void *s,PcWin &w,float gx,float gy){
    auto &n=portable_pcui_name;float cx,cy;if(!n.built||!node_world(s,w.content,&cx,&cy))return false;
    const float x=gx-cx,y=gy-cy;const u64 now=host.now();
    if(fabsf(y+246.0f)<26.0f&&fabsf(x)<420.0f){fgo_frontend_view_pointer(frontend(),now,5,0);return true;}
    for(int i=0;i<n.keys;++i){const float kx=NAME_KEY_X0+NAME_KEY_DX*(float)(i%FGO_OSK_COLUMNS),ky=NAME_KEY_Y0+NAME_KEY_DY*(float)(i/FGO_OSK_COLUMNS);
        if(fabsf(x-kx)<NAME_KEY_DX*0.5f&&fabsf(y-ky)<NAME_KEY_DY*0.5f){fgo_frontend_view_pointer(frontend(),now,3,i);return true;}}
    const float ay=portable_pc_ui_name_act_y(n.rows);
    for(int a=0;a<4;++a)if(fabsf(x-(-345.0f+NAME_ACT_DX*(float)a))<NAME_ACT_DX*0.5f&&fabsf(y-ay)<NAME_KEY_DY*0.5f){fgo_frontend_view_pointer(frontend(),now,4,a);return true;}
    return false;
}
/* components first, then the nodes: the two containers leave the window (0x230660) and go with their children */
void portable_pc_ui_content_release(void *s,PcWin &w){
    
    if(&w==&portable_pcui.screen)portable_pc_ui_name_release(s);
    for(int i=0;i<w.buttons;++i){auto &b=w.btn[i];image_release(s,b.b);transform_release(s,b.tr);text_release(s,b.t);transform_release(s,b.ttr);b.kind=-1;}follow_release(s,w.btns_f);
    for(int i=0;i<w.rows;++i){auto &r=w.row[i];image_release(s,r.img);text_release(s,r.dt);transform_release(s,r.dtr);text_release(s,r.t);transform_release(s,r.tr);}
    image_release(s,w.frame_img);transform_release(s,w.frame_tr);node_release(s,w.frame_node);
    text_release(s,w.body_t);transform_release(s,w.body_tr);follow_release(s,w.content_f);
    text_release(s,w.hint_t);transform_release(s,w.hint_tr);text_release(s,w.note_t);transform_release(s,w.note_tr);
    node_detach(s,w.content);node_detach(s,w.btns);node_detach(s,w.hint_node);node_detach(s,w.note_node);
    for(int i=0;i<w.buttons;++i){node_release(s,w.btn[i].tn);node_release(s,w.btn[i].node);}w.buttons=0;
    for(int i=0;i<w.rows;++i){node_release(s,w.row[i].dn);node_release(s,w.row[i].node);}w.rows=0;
    w.framed=false;node_release(s,w.body_node);node_release(s,w.content);node_release(s,w.btns);node_release(s,w.hint_node);node_release(s,w.note_node);
}
/* the content of a window: title, body, rows, buttons (rebuilt only when their shape changes) */
void portable_pc_ui_content(void *s,PcWin &w,const char *title,const char *body,const fgo_frontend_view_row *rows,int nrows,
                                   const fgo_frontend_view_button *buttons,int nbuttons,const char *hints,const char *notice,int screen=0){
    auto &u=portable_pcui;
    /* the appearance step shows the original gender selection's two Master diamonds (SEL_GENDER btn_male / btn_female) */
    const bool gender=screen==FGO_VIEW_CREATE_LOOK&&nrows==2;
    std::string shape=gender?"G":"";shape+=title;shape+='\x1f';shape+=body;shape+='\x1f';
    for(int i=0;i<nrows;++i){shape+=rows[i].label;shape+='\x1e';shape+=rows[i].detail;shape+='\x1d';}
    for(int i=0;i<nbuttons;++i){shape+=(char)('A'+buttons[i].kind);shape+=buttons[i].label;shape+='';}
    shape+='\x1f';shape+=hints;shape+='\x1f';shape+=notice;
    if(shape!=w.shape){
        const bool first=w.shape.empty();w.shape=shape;if(!first)++u.rebuilt;
        portable_pc_ui_content_release(s,w);
        text_set(s,w.title_t,title);
        const u64 ae=image_ae(w.win);
        node_child(s,w.win_node,w.content);node_name(s,w.content,"pcr_content");add_follow(s,w.content,w.content_f,ae,"p_win_main_c");
        node_reserve(s,w.content,(u32)(2*nrows+2));
        /* vertical layout inside the window's text area (about -270 .. +230 around p_win_main_c) */
        char wrapped[1200]="";if(body&&*body)wrap(body,wrapped,sizeof wrapped,nrows?70:64);
        int body_lines=wrapped[0]?1:0;for(const char *q=wrapped;*q;++q)body_lines+=*q=='\n';
        const float body_lh=36.0f,body_h=body_lines*body_lh;
        float rows_h=0;for(int i=0;i<nrows;++i)rows_h+=gender?(i?0.0f:330.0f):rows[i].detail[0]?72.0f:52.0f;
        const float gap=body_lines&&nrows?24.0f:0.0f,total=body_h+gap+rows_h;
        float y=gender?-262.0f:-20.0f-total*0.5f;if(y<-262.0f)y=-262.0f;
        if(body_lines){node_child(s,w.content,w.body_node);node_name(s,w.body_node,"pcr_body");add_transform(s,w.body_node,w.body_tr);
            transform_move(w.body_tr,0.0f,y+body_h*0.5f);add_text(s,w.body_node,w.body_t,0x1c,wrapped);y+=body_h+gap;}
        /* the game's selection frame, stretched to a list row (created first: under the rows' text) */
        if(nrows&&!gender){node_child(s,w.content,w.frame_node);node_name(s,w.frame_node,"btn_sel");add_transform(s,w.frame_node,w.frame_tr);
            add_image(s,w.frame_node,w.frame_img);image_bind(s,w.frame_img,u.key_scene,"btn_sel",8,true);transform_scale(w.frame_tr,2.95f,0.72f);node_visible(s,w.frame_node,false);}
        if(gender){const float cy=y+200.0f;
            for(int i=0;i<2;++i){auto &r=w.row[w.rows++];r.h=330.0f;r.y=cy;
                node_child(s,w.content,r.node);node_name(s,r.node,i?"btn_female":"btn_male");add_transform(s,r.node,r.tr);transform_move(r.tr,i?300.0f:-300.0f,cy);
                add_image(s,r.node,r.img);image_bind(s,r.img,u.gender_scene,i?"btn_female":"btn_male",ST_OFF,false);r.state=ST_OFF;}}
        for(int i=0;!gender&&i<nrows&&i<FGO_VIEW_ROWS;++i){auto &r=w.row[w.rows++];const bool two=rows[i].detail[0]!=0;r.h=two?72.0f:52.0f;r.y=y+r.h*0.5f;
            node_child(s,w.content,r.node);node_name(s,r.node,"pcr_row");add_transform(s,r.node,r.tr);transform_move(r.tr,0.0f,two?r.y-12.0f:r.y);
            add_text(s,r.node,r.t,0x20,rows[i].label);
            if(two){node_child(s,w.content,r.dn);node_name(s,r.dn,"pcr_row_detail");add_transform(s,r.dn,r.dtr);transform_move(r.dtr,0.0f,r.y+19.0f);
                add_text(s,r.dn,r.dt,0x16,rows[i].detail);}
            y+=r.h;}
        /* the buttons as 0x2282d0 builds them (placeholder follower + stateful image from its _off state), in a container
           under the window node: placeholders are relative to the window's AE image */
        if(nbuttons){node_child(s,w.win_node,w.btns);node_name(s,w.btns,"pcr_buttons");node_reserve(s,w.btns,(u32)nbuttons);
            add_follow(s,w.btns,w.btns_f,ae,"p_btn_center_c");}
        /* one centred, two on the window's own left / right places (+-252), three 330 apart */
        const float spacing=nbuttons==2?505.0f:330.0f;
        for(int i=0;i<nbuttons&&i<FGO_VIEW_BUTTONS;++i){int set=0;const char *layer="";const bool art=portable_pc_ui_button_art(buttons[i].label,&set,&layer);
            auto &b=w.btn[w.buttons++];node_child(s,w.btns,b.node);node_name(s,b.node,layer);add_transform(s,b.node,b.tr);
            transform_move(b.tr,((float)i-(float)(nbuttons-1)*0.5f)*spacing,0.0f);
            add_image(s,b.node,b.b);image_bind(s,b.b,set==2?u.opt_scene:set?u.menu_scene:u.key_scene,layer,art?ST_OFF:8u,!art);b.kind=buttons[i].kind;b.state=art?ST_OFF:8u;b.text=!art;
            if(!art){node_reserve(s,b.node,1);node_child(s,b.node,b.tn);node_name(s,b.tn,"pcr_button_label");add_transform(s,b.tn,b.ttr);add_text(s,b.tn,b.t,0x1e,buttons[i].label);}}
        /* the controller / keyboard prompts and the notice: on the root, outside the window */
        if(hints&&*hints){node_child(s,w.root,w.hint_node);node_name(s,w.hint_node,"pcr_hints");add_transform(s,w.hint_node,w.hint_tr);transform_move(w.hint_tr,960.0f,1046.0f);
            add_text(s,w.hint_node,w.hint_t,0x18,hints);text_colour(s,w.hint_t,C_INK);}
        if(notice&&*notice){node_child(s,w.root,w.note_node);node_name(s,w.note_node,"pcr_notice");add_transform(s,w.note_node,w.note_tr);transform_move(w.note_tr,960.0f,132.0f);
            add_text(s,w.note_node,w.note_t,0x1c,notice);text_colour(s,w.note_t,C_INK);}
    }
    /* focus, enabled and selection: colours and button states only */
    bool framed=false;
    for(int i=0;i<w.rows&&i<nrows;++i){auto &r=w.row[i];const auto &v=rows[i];
        if(v.focused&&w.frame_node.v&&!r.img.v){transform_move(w.frame_tr,0.0f,r.y);if(r.h>60.0f)transform_scale(w.frame_tr,2.95f,0.98f);else transform_scale(w.frame_tr,2.95f,0.72f);framed=true;}
        if(r.img.v){const u32 want=v.focused||v.selected?ST_ON:ST_OFF;if(r.state!=want){image_state(s,r.img,want);r.state=want;}continue;}
        text_colour(s,r.t,v.focused?C_GOLD:v.enabled?C_TEXT:C_OFF,v.enabled?1.0f:0.6f);
        if(r.dt.v)text_colour(s,r.dt,v.focused?C_GOLD_DIM:C_DIM,v.enabled?1.0f:0.6f);
        if(v.selected&&!v.focused)text_colour(s,r.t,C_GOLD_DIM);}
    if(w.frame_node.v&&framed!=w.framed){node_visible(s,w.frame_node,framed);w.framed=framed;}
    for(int i=0;i<w.buttons&&i<nbuttons;++i){auto &b=w.btn[i];
        if(b.text){text_colour(s,b.t,!buttons[i].enabled?C_OFF:buttons[i].focused?C_GOLD:C_TEXT);continue;}   /* the frame stays, the label shows the focus */
        const u32 want=!buttons[i].enabled?ST_NONE:buttons[i].focused?ST_ON:ST_OFF;
        if(b.b.v&&b.state!=want){image_state(s,b.b,want);b.state=want;}}
}
void portable_pc_ui_open(void *s,PcWin &w,u32 layer,bool dim){
    auto &u=portable_pcui;
    node_root(s,w.root);node_name(s,w.root,w.name);node_reserve(s,w.root,5);add_transform(s,w.root,w.root_tr);
    /* the screen window stands on the selector's own background (SEL_CMN bg, full screen), which hides the attract mode's
       arcade notices; a dialog dims what is under it (win_bg) */
    if(!dim){const char *bgl=[]{const char *e=getenv("FGO_PC_UI_BG");return e?e:"bg";}();
        if(*bgl&&strcmp(bgl,"none")){node_child(s,w.root,w.back_node);node_name(s,w.back_node,"pcr_back");add_image(s,w.back_node,w.back);image_bind(s,w.back,u.cmn_scene,bgl,ST_LOOP,true);}}
    if(dim){node_child(s,w.root,w.bg_node);node_name(s,w.bg_node,"win_bg");add_image(s,w.bg_node,w.bg);image_bind(s,w.bg,u.cmn_scene,"win_bg",ST_IN,true);}
    node_child(s,w.root,w.win_node);node_name(s,w.win_node,"win");node_reserve(s,w.win_node,6);
    add_image(s,w.win_node,w.win);image_bind(s,w.win,u.key_scene,"win",ST_IN,true);
    node_child(s,w.win_node,w.title_node);node_name(s,w.title_node,"text_title");add_follow(s,w.title_node,w.title_f,image_ae(w.win),"p_win_title_c");
    add_text(s,w.title_node,w.title_t,0x24,"");
    w.layer=scene_layer(s,2,layer);scene_add(s,w.root,w.layer);w.stage=1;w.stage_pass=host.passes();w.shape.clear();++u.built;
}
void portable_pc_ui_release(void *s,PcWin &w){
    auto &u=portable_pcui;if(!w.root.v)return;
    scene_remove(s,w.root);
    portable_pc_ui_content_release(s,w);
    text_release(s,w.title_t);follow_release(s,w.title_f);node_release(s,w.title_node);
    image_release(s,w.win);node_release(s,w.win_node);image_release(s,w.bg);node_release(s,w.bg_node);image_release(s,w.back);node_release(s,w.back_node);
    transform_release(s,w.root_tr);node_release(s,w.root);w.stage=0;w.shape.clear();++u.released;
}
/* per pass: _in -> _loop, _out -> released */
void portable_pc_ui_animate(void *s,PcWin &w,const char *what){
    const u32 frame=host.passes();
    if(w.stage==1&&(image_done(s,w.win)||frame-w.stage_pass>90)){image_state(s,w.win,ST_LOOP);if(w.bg.v)image_state(s,w.bg,ST_LOOP);w.stage=2;
        log("portable.pc_ui %s window shown (_in %u passes) pass=%u",what,frame-w.stage_pass,frame);w.stage_pass=frame;}
    else if(w.stage==3&&(image_done(s,w.win)||frame-w.stage_pass>90)){portable_pc_ui_release(s,w);log("portable.pc_ui %s window closed (_out) and released pass=%u",what,frame);}
}
void portable_pc_ui_close(void *s,PcWin &w){
    if(w.stage!=1&&w.stage!=2)return;
    image_state(s,w.win,ST_OUT);if(w.bg.v)image_state(s,w.bg,ST_OUT);w.stage=3;w.stage_pass=host.passes();}
void portable_pc_ui_layouts_free(void *s){
    auto &u=portable_pcui;if(!u.cmn.made&&!u.key.made&&!u.menu.made)return;
    scene_free(s,u.cmn_scene);scene_free(s,u.key_scene);scene_free(s,u.menu_scene);scene_free(s,u.gender_scene);scene_free(s,u.opt_scene);
    layout_free(s,u.cmn);layout_free(s,u.key);layout_free(s,u.menu);layout_free(s,u.gender);layout_free(s,u.opt);
    u.loading=u.ready=false;log("portable.pc_ui layouts SEL_CMN / KEY_WIN / SEL_MAIN_MENU released pass=%u",host.passes());
}
bool portable_pc_ui_layouts(void *s){
    auto &u=portable_pcui;const u32 frame=host.passes();if(u.ready)return true;
    if(!u.loading){layout_load(s,u.cmn,"SEL_CMN");layout_load(s,u.key,"KEY_WIN");layout_load(s,u.menu,"SEL_MAIN_MENU");layout_load(s,u.gender,"SEL_GENDER");layout_load(s,u.opt,"GAM_OPTION");u.loading=true;u.load_pass=frame;
        log("portable.pc_ui layouts SEL_CMN, KEY_WIN and SEL_MAIN_MENU requested from the game's AET / sprite managers pass=%u",frame);return false;}
    if(layout_ready(s,u.cmn)&&layout_ready(s,u.key)&&layout_ready(s,u.menu)&&layout_ready(s,u.gender)&&layout_ready(s,u.opt)){
        scene_of(s,u.cmn,u.cmn_scene,0);scene_of(s,u.key,u.key_scene,0);scene_of(s,u.menu,u.menu_scene,0);scene_of(s,u.gender,u.gender_scene,0);scene_of(s,u.opt,u.opt_scene,0);u.ready=true;
        log("portable.pc_ui layouts ready after %u passes",frame-u.load_pass);return true;}
    return false;
}
/* a pointer press on a drawn row or button (game coordinates) */
void portable_pc_ui_hit(void *s,float gx,float gy){
    auto &u=portable_pcui;const auto &v=u.view;
    auto in=[](float x,float y,float cx,float cy,float hw,float hh){return x>=cx-hw&&x<=cx+hw&&y>=cy-hh&&y<=cy+hh;};
    PcWin &w=v.dialog&&u.dialog.stage==2?u.dialog:u.screen;if(w.stage!=2)return;
    const int nb=v.dialog&&&w==&u.dialog?v.dialog_buttons:v.buttons;
    for(int i=0;i<w.buttons&&i<nb;++i){float x,y;
        if(node_world(s,w.btn[i].node,&x,&y)&&in(gx,gy,x,y,150.0f,36.0f)){++u.pointer_actions;
            log("portable.pc_ui pointer on button %d (%.0f,%.0f) pass=%u",i,gx,gy,host.passes());
            fgo_frontend_view_pointer(frontend(),host.now(),&w==&u.dialog?2:1,i);return;}}
    if(&w!=&u.screen)return;
    if(v.screen==FGO_VIEW_CREATE_NAME&&portable_pc_ui_name_hit(s,w,gx,gy)){++u.pointer_actions;
        log("portable.pc_ui pointer on the name keyboard (%.0f,%.0f) pass=%u",gx,gy,host.passes());return;}
    for(int i=0;i<w.rows&&i<v.rows;++i){float x,y;if(node_world(s,w.row[i].node,&x,&y)){const float cy=y+(w.row[i].dn.v?12.0f:0.0f);
            if(in(gx,gy,x,cy,w.row[i].img.v?200.0f:440.0f,w.row[i].h*0.5f)){++u.pointer_actions;
                log("portable.pc_ui pointer on row %d (%.0f,%.0f) pass=%u",v.first+i,gx,gy,host.passes());
                fgo_frontend_view_pointer(frontend(),host.now(),0,v.first+i);return;}}}
}
bool portable_pc_ui_pointer(const fgo_pointer_event *e){
    auto &u=portable_pcui;
    if(portable_pc_ui_mode()!=1||!u.external||!u.view.native||u.screen.stage!=2)return false;
    if(e->kind==FGO_POINTER_DOWN){u.down=true;u.down_x=(float)e->x/65535.0f*1919.0f;u.down_y=(float)e->y/65535.0f*1079.0f;}
    return true;
}
/* ---- UI cues: the front end and the settings menu report semantic events (graphics.h fgo_ui_event); the most important
   of a pass is played here, on the guest's main thread, the way the game option window plays its own (0x3d1ba0: sy1 for
   its choices, sy2 for its close button) through the game's sound engine and its common bank se_cmn (loaded at start).
   FGO_PC_UI_SOUND=0 turns them off. */
int portable_pc_ui_cue_rank(int e){
    return e==FGO_UI_EVENT_ERROR?5:e==FGO_UI_EVENT_OPEN||e==FGO_UI_EVENT_CLOSE?4:e==FGO_UI_EVENT_CONFIRM||e==FGO_UI_EVENT_CANCEL?3:e==FGO_UI_EVENT_CHANGE?2:e?1:0;}
void portable_pc_ui_event(uint32_t event){auto &u=portable_pcui;if(portable_pc_ui_cue_rank((int)event)>=portable_pc_ui_cue_rank(u.cue))u.cue=(int)event;}
const char *portable_pc_ui_cue_name(int e){
    switch(e){case FGO_UI_EVENT_MOVE:return "sy1a";case FGO_UI_EVENT_CHANGE:case FGO_UI_EVENT_CONFIRM:return "sy1";case FGO_UI_EVENT_CANCEL:return "sy2";
    case FGO_UI_EVENT_OPEN:return "sys_win_op_01";case FGO_UI_EVENT_CLOSE:return "sys_win_cl_01";case FGO_UI_EVENT_ERROR:return "sys_attention_01";default:return nullptr;}}
void portable_pc_ui_cues(void *s){
    auto &u=portable_pcui;const int e=u.cue;u.cue=0;if(!e)return;
    const bool off=[]{const char *v=getenv("FGO_PC_UI_SOUND");return v&&!strcmp(v,"0");}();
    const char *cue=portable_pc_ui_cue_name(e);if(off||!cue)return;
    play_cue(s,cue);++u.cues;
    if(u.cues<=64)log("portable.pc_ui cue %s (event %d) pass=%u",cue,e,host.passes());
}

/* ---- The in-game settings menu as the original game option window. The overlay keeps the menu: its pages, values, live
   application, settings files, keyboard and gamepad input (overlay.h fgo_overlay_menu_view); this draws it with the window
   the game's own option menu uses (0x3d0e80): the SEL_CMN dimmer (win_bg, with its SEL_CMN_win_bg sprite) and the
   GAM_OPTION window win_game_option ("Game Options", its base from the GAM_OPTION_win_base_01 slices) with its close
   button (btn_close on p_btn_close_c), set up with the same calls in the same order; the page follows the window's own
   content place (p_info_contents_c). Pages are tabs in the game's font; a row is its label and value, with the original
   -/+ buttons (KEY_WIN btn_minus / btn_plus) for values and the game's selection frame (KEY_WIN btn_sel) on the focused
   row; the buttons are the original Confirm, Cancel and Reset to Default. A pending Quit / Return to main menu is a
   KEY_WIN confirmation above it. */
enum{PCSET_ROWS=12};
float portable_pc_ui_set_f(const char *name,float d){const char *e=getenv(name);return e&&*e?(float)atof(e):d;}
static constexpr float SET_TAB_Y=-318.0f,SET_TAB_DX=196.0f,SET_ROW_Y0=-256.0f,SET_ROW_DY=44.0f,SET_LABEL_X=-446.0f,SET_VALUE_X=258.0f,
                   SET_MINUS_X=64.0f,SET_PLUS_X=452.0f,SET_HELP_Y=286.0f,SET_BTN_Y=352.0f,SET_BTN_DX=330.0f;
float portable_pc_ui_set_pm_scale(){const float k=portable_pc_ui_set_f("FGO_PC_UI_SET_PM",0.5f);return k;}
struct PcSet{
    int stage=0;u32 stage_pass=0,layer=0;
    H root,root_tr,bg_node,bg,win_node,win,close,content,content_f,focus_node,focus_tr,focus_img,hint_node,hint_tr,hint_t;
    Hit hit;
    struct Cell{H n,tr,t;u32 colour=0;std::string text;};
    Cell tab[FGO_MENU_VIEW_TABS],help;
    struct Row{Cell label,value;H mn,mtr,minus,pn,ptr,plus;u32 mstate=0,pstate=0;int index=-1;} row[PCSET_ROWS];int rows=0,first=0;
    struct Btn{H n,tr,b,tn,ttr,t;u32 state=0;bool text=false;} btn[FGO_MENU_VIEW_BUTTONS];int buttons=0;
    std::string shape,hints;bool down=false;float dx=0,dy=0;u32 wait_pass=0;bool waiting=false,content_built=false,hid=false;
    unsigned built=0,released=0,actions=0;
};
PcSet portable_pcui_set;
PcWin portable_pcui_set_dialog;
void portable_pc_ui_set_cell(void *s,H &parent,PcSet::Cell &c,float x,float y,u32 size,const char *text,u32 flags=0x10024){
    node_child(s,parent,c.n);node_name(s,c.n,"pcr_set_text");add_transform(s,c.n,c.tr);transform_move(c.tr,x,y);
    add_text(s,c.n,c.t,size,text,0,flags);c.colour=0;c.text=text;}
void portable_pc_ui_set_text(void *s,PcSet::Cell &c,const char *text,u32 colour,float opacity=1.0f){
    if(!c.t.v)return;if(c.text!=text){text_set(s,c.t,text);c.text=text;}if(c.colour!=colour){text_colour(s,c.t,colour,opacity);c.colour=colour;}}
void portable_pc_ui_set_drop(void *s,PcSet::Cell &c){text_release(s,c.t);transform_release(s,c.tr);node_release(s,c.n);c.text.clear();c.colour=0;}
/* components first, then the nodes (the page's children go with the page node when the window is released) */
void portable_pc_ui_set_content_release(void *s){
    auto &w=portable_pcui_set;if(!w.content_built)return;
    for(auto &c:w.tab)portable_pc_ui_set_drop(s,c);portable_pc_ui_set_drop(s,w.help);
    for(int i=0;i<w.rows;++i){auto &r=w.row[i];portable_pc_ui_set_drop(s,r.label);portable_pc_ui_set_drop(s,r.value);
        image_release(s,r.minus);transform_release(s,r.mtr);node_detach(s,r.mn);node_release(s,r.mn);
        image_release(s,r.plus);transform_release(s,r.ptr);node_detach(s,r.pn);node_release(s,r.pn);r.index=-1;}
    w.rows=0;
    for(int i=0;i<w.buttons;++i){auto &b=w.btn[i];image_release(s,b.b);transform_release(s,b.tr);text_release(s,b.t);transform_release(s,b.ttr);
        node_release(s,b.tn);node_detach(s,b.n);node_release(s,b.n);}
    w.buttons=0;image_release(s,w.focus_img);transform_release(s,w.focus_tr);node_detach(s,w.focus_node);node_release(s,w.focus_node);
    text_release(s,w.hint_t);transform_release(s,w.hint_tr);node_detach(s,w.hint_node);node_release(s,w.hint_node);
    /* the text cells leave the page too (their handles were released above; detach needs them, so detach first next time) */
    w.content_built=false;w.hints.clear();
}
/* the page: rebuilt when its shape changes (tab, first row, rows and their kinds); everything else is updated in place */
void portable_pc_ui_set_content(void *s,const fgo_overlay_menu_view &v){
    auto &u=portable_pcui;auto &w=portable_pcui_set;
    const int focus=v.focus<v.rows?v.focus:-1;int first=w.first;
    if(focus>=0){if(focus<first)first=focus;if(focus>=first+PCSET_ROWS)first=focus-PCSET_ROWS+1;}
    if(first>v.rows-PCSET_ROWS)first=v.rows-PCSET_ROWS;if(first<0)first=0;
    std::string shape;shape+=(char)('0'+v.tab);shape+=(char)('A'+first);
    for(int i=0;i<v.rows;++i){shape+=v.row[i].label;shape+=(char)('a'+v.row[i].kind);shape+='\x1e';}
    if(shape!=w.shape||!w.content_built){
        /* a rebuilt page: the old page node leaves the window with everything on it, a new one follows the same place */
        portable_pc_ui_set_content_release(s);
        follow_release(s,w.content_f);node_detach(s,w.content);node_release(s,w.content);
        node_child(s,w.win_node,w.content);node_name(s,w.content,"pcr_settings_page");add_follow(s,w.content,w.content_f,image_ae(w.win),"p_info_contents_c");
        if(!w.shape.empty())++u.rebuilt;w.shape=shape;w.first=first;
        node_reserve(s,w.content,(u32)(FGO_MENU_VIEW_TABS+4+PCSET_ROWS*4+FGO_MENU_VIEW_BUTTONS));
        for(int t=0;t<v.tabs&&t<FGO_MENU_VIEW_TABS;++t)portable_pc_ui_set_cell(s,w.content,w.tab[t],((float)t-(float)(v.tabs-1)*0.5f)*SET_TAB_DX,SET_TAB_Y,0x1e,v.tab_name[t]);
        /* the game's selection frame stretched to a row (created before the rows: drawn under their text) */
        node_child(s,w.content,w.focus_node);node_name(s,w.focus_node,"btn_sel");add_transform(s,w.focus_node,w.focus_tr);
        add_image(s,w.focus_node,w.focus_img);image_bind(s,w.focus_img,u.key_scene,"btn_sel",8,true);
        const float fsx=portable_pc_ui_set_f("FGO_PC_UI_SET_FRAME",3.15f),fsy=portable_pc_ui_set_f("FGO_PC_UI_SET_FRAME_Y",0.62f);transform_scale(w.focus_tr,fsx,fsy);
        for(int i=first;i<v.rows&&w.rows<PCSET_ROWS;++i){auto &r=w.row[w.rows];const float y=SET_ROW_Y0+SET_ROW_DY*(float)w.rows;++w.rows;r.index=i;
            const u32 lflags=(u32)strtoul(getenv("FGO_PC_UI_SET_LFLAGS")?getenv("FGO_PC_UI_SET_LFLAGS"):"0x10020",nullptr,0);
            portable_pc_ui_set_cell(s,w.content,r.label,SET_LABEL_X,y,0x1c,v.row[i].label,lflags);
            portable_pc_ui_set_cell(s,w.content,r.value,SET_VALUE_X,y,0x1c,"");
            if(v.row[i].kind==FGO_MENU_ROW_CHOICE||v.row[i].kind==FGO_MENU_ROW_RANGE){const float k=portable_pc_ui_set_pm_scale();
                node_child(s,w.content,r.mn);node_name(s,r.mn,"btn_minus");add_transform(s,r.mn,r.mtr);transform_move(r.mtr,SET_MINUS_X,y);transform_scale(r.mtr,k,k);
                add_image(s,r.mn,r.minus);image_bind(s,r.minus,u.key_scene,"btn_minus",ST_OFF,false);r.mstate=ST_OFF;
                node_child(s,w.content,r.pn);node_name(s,r.pn,"btn_plus");add_transform(s,r.pn,r.ptr);transform_move(r.ptr,SET_PLUS_X,y);transform_scale(r.ptr,k,k);
                add_image(s,r.pn,r.plus);image_bind(s,r.plus,u.key_scene,"btn_plus",ST_OFF,false);r.pstate=ST_OFF;}}
        portable_pc_ui_set_cell(s,w.content,w.help,0.0f,SET_HELP_Y,0x18,"");
        for(int b=0;b<v.buttons&&b<FGO_MENU_VIEW_BUTTONS;++b){auto &x=w.btn[w.buttons++];int set=0;const char *layer="";const bool art=portable_pc_ui_button_art(v.button[b],&set,&layer);
            node_child(s,w.content,x.n);node_name(s,x.n,layer);add_transform(s,x.n,x.tr);transform_move(x.tr,((float)b-(float)(v.buttons-1)*0.5f)*SET_BTN_DX,SET_BTN_Y);
            add_image(s,x.n,x.b);image_bind(s,x.b,set==2?u.opt_scene:set?u.menu_scene:u.key_scene,layer,art?ST_OFF:8u,!art);x.state=art?ST_OFF:8u;x.text=!art;
            if(!art){node_reserve(s,x.n,1);node_child(s,x.n,x.tn);node_name(s,x.tn,"pcr_button_label");add_transform(s,x.tn,x.ttr);add_text(s,x.tn,x.t,0x1e,v.button[b]);}}
        node_child(s,w.root,w.hint_node);node_name(s,w.hint_node,"pcr_hints");add_transform(s,w.hint_node,w.hint_tr);transform_move(w.hint_tr,960.0f,1046.0f);
        add_text(s,w.hint_node,w.hint_t,0x18,"");text_colour(s,w.hint_t,C_INK);
        w.content_built=true;
    }
    for(int t=0;t<v.tabs&&t<FGO_MENU_VIEW_TABS;++t)portable_pc_ui_set_text(s,w.tab[t],v.tab_name[t],t==v.tab?C_GOLD:C_DIM,t==v.tab?1.0f:0.75f);
    bool framed=false;
    for(int i=0;i<w.rows;++i){auto &r=w.row[i];const auto &x=v.row[r.index];const bool f=x.focused&&!v.confirm;
        const bool info=x.kind==FGO_MENU_ROW_INFO;char value[160];
        if(x.kind==FGO_MENU_ROW_ACTION)value[0]=0;else{snprintf(value,sizeof value,"%s",x.value);const size_t cap=info?34:44;if(strlen(value)>cap){value[cap-3]=value[cap-2]=value[cap-1]='.';value[cap]=0;}}
        portable_pc_ui_set_text(s,r.label,x.label,f?C_GOLD:info?C_DIM:x.restart_changed?C_RED:C_TEXT,info?0.85f:1.0f);
        portable_pc_ui_set_text(s,r.value,value,f?C_GOLD:info?C_DIM:C_TEXT,info?0.85f:1.0f);
        if(r.minus.v){const u32 m=x.kind==FGO_MENU_ROW_RANGE&&x.first?ST_NONE:f?ST_ON:ST_OFF,pl=x.kind==FGO_MENU_ROW_RANGE&&x.last?ST_NONE:f?ST_ON:ST_OFF;
            if(r.mstate!=m){image_state(s,r.minus,m);r.mstate=m;}if(r.pstate!=pl){image_state(s,r.plus,pl);r.pstate=pl;}}
        if(f){transform_move(w.focus_tr,0.0f,SET_ROW_Y0+SET_ROW_DY*(float)i);framed=true;}}
    node_visible(s,w.focus_node,framed);
    for(int b=0;b<w.buttons;++b){auto &x=w.btn[b];const bool f=v.focus==v.rows&&v.button_focus==b&&!v.confirm;
        if(x.text){text_colour(s,x.t,f?C_GOLD:C_TEXT);continue;}const u32 want=f?ST_ON:ST_OFF;if(x.state!=want){image_state(s,x.b,want);x.state=want;}}
    /* under a pending confirmation the page's own help and prompts give way to the confirmation's */
    portable_pc_ui_set_text(s,w.help,v.confirm?"":v.status[0]?v.status:v.help,v.status[0]?C_GOLD:C_DIM);
    if(w.hint_node.v)node_visible(s,w.hint_node,!v.confirm);
    if(w.hints!=v.hints&&w.hint_t.v){text_set(s,w.hint_t,v.hints);w.hints=v.hints;}
}
void portable_pc_ui_set_open(void *s){
    auto &u=portable_pcui;auto &w=portable_pcui_set;
    node_root(s,w.root);node_name(s,w.root,"pcr_settings");node_reserve(s,w.root,4);add_transform(s,w.root,w.root_tr);
    /* as 0x3d0e80: the dimmer with its sprite (blocking touches under it), the window with its base, its close button */
    node_child(s,w.root,w.bg_node);node_name(s,w.bg_node,"win_bg");add_image(s,w.bg_node,w.bg);image_bind(s,w.bg,u.cmn_scene,"win_bg",ST_LOOP,true);
    image_base(s,w.bg_node,w.bg,"SEL_CMN_win_bg.pic",false,false);image_block(s,w.bg,true);
    node_child(s,w.root,w.win_node);node_name(s,w.win_node,"win_game_option");node_reserve(s,w.win_node,8);
    add_image(s,w.win_node,w.win);image_bind(s,w.win,u.opt_scene,"win_game_option",ST_IN,true);
    image_base(s,w.win_node,w.win,"GAM_OPTION_win_base_01",true,true);
    hit_make(s,w.hit,u.opt_scene);button(s,w.close,image_ae(w.win),u.opt_scene,"btn_close","p_btn_close_c",&w.hit);
    w.content_built=false;w.shape.clear();w.first=0;
    w.layer=scene_layer(s,2,0x2f);scene_add(s,w.root,w.layer);w.stage=1;w.stage_pass=host.passes();++w.built;++u.built;
    log("portable.pc_ui settings: the game option window (GAM_OPTION win_game_option) built pass=%u",w.stage_pass);
}
void portable_pc_ui_set_release(void *s){
    auto &u=portable_pcui;auto &w=portable_pcui_set;if(!w.root.v)return;
    scene_remove(s,w.root);portable_pc_ui_set_content_release(s);
    follow_release(s,w.content_f);node_detach(s,w.content);node_release(s,w.content);
    image_release(s,w.close);hit_free(s,w.hit);image_release(s,w.win);node_release(s,w.win_node);image_release(s,w.bg);node_release(s,w.bg_node);
    transform_release(s,w.root_tr);node_release(s,w.root);w.stage=0;w.shape.clear();++w.released;++u.released;
    log("portable.pc_ui settings window released pass=%u",host.passes());
}
void portable_pc_ui_set_animate(void *s){
    auto &w=portable_pcui_set;const u32 frame=host.passes();
    if(w.stage==1&&(image_done(s,w.win)||frame-w.stage_pass>90)){image_state(s,w.win,ST_LOOP);w.stage=2;
        log("portable.pc_ui settings window shown (_in %u passes) pass=%u",frame-w.stage_pass,frame);w.stage_pass=frame;}
    else if(w.stage==3&&(image_done(s,w.win)||frame-w.stage_pass>90))portable_pc_ui_set_release(s);
}
void portable_pc_ui_set_close(void *s){
    auto &w=portable_pcui_set;if(w.stage!=1&&w.stage!=2)return;
    image_state(s,w.win,ST_OUT);image_state(s,w.bg,ST_OUT);w.stage=3;w.stage_pass=host.passes();}
/* the PC screens under the window: their windows, prompts and notices are hidden, their opaque selector background stays
   (it keeps hiding the attract mode's arcade notices) */
void portable_pc_ui_set_screens_visible(void *s,bool on){
    auto &u=portable_pcui;
    for(PcWin *w:{&u.screen,&u.dialog}){if(w->win_node.v)node_visible(s,w->win_node,on);if(w->hint_node.v)node_visible(s,w->hint_node,on);
        if(w->note_node.v)node_visible(s,w->note_node,on);if(w->bg_node.v)node_visible(s,w->bg_node,on);}
}
/* a pointer press on the drawn settings (game coordinates) */
void portable_pc_ui_set_hit(void *s,const fgo_overlay_menu_view &v,float gx,float gy){
    auto &w=portable_pcui_set;auto &d=portable_pcui_set_dialog;
    auto act=[&](int a,int i,int dir,const char *what){++w.actions;++portable_pcui.pointer_actions;fgo_overlay_menu_action(overlay(),a,i,dir);
        log("portable.pc_ui settings pointer %s %d dir %d (%.0f,%.0f) pass=%u",what,i,dir,gx,gy,host.passes());};
    if(v.confirm){if(d.stage!=2)return;
        for(int i=0;i<d.buttons;++i){float x,y;if(node_world(s,d.btn[i].node,&x,&y)&&fabsf(gx-x)<150.0f&&fabsf(gy-y)<36.0f){
            act(i?FGO_MENU_ACT_CONFIRM_NO:FGO_MENU_ACT_CONFIRM_YES,i,0,"confirmation");return;}}
        return;}
    if(w.stage!=2)return;
    {H n;n.v=image_node(w.close);float x,y;if(n.v&&node_world(s,n,&x,&y)&&fabsf(gx-x)<44.0f&&fabsf(gy-y)<44.0f){act(FGO_MENU_ACT_CLOSE,0,0,"close");return;}}
    float cx,cy;if(!node_world(s,w.content,&cx,&cy))return;const float x=gx-cx,y=gy-cy;
    for(int t=0;t<v.tabs;++t)if(fabsf(x-((float)t-(float)(v.tabs-1)*0.5f)*SET_TAB_DX)<SET_TAB_DX*0.5f&&fabsf(y-SET_TAB_Y)<24.0f){act(FGO_MENU_ACT_TAB,t,0,"tab");return;}
    for(int b=0;b<w.buttons;++b)if(fabsf(x-((float)b-(float)(w.buttons-1)*0.5f)*SET_BTN_DX)<150.0f&&fabsf(y-SET_BTN_Y)<36.0f){act(FGO_MENU_ACT_BUTTON,b,0,"button");return;}
    for(int i=0;i<w.rows;++i){const float ry=SET_ROW_Y0+SET_ROW_DY*(float)i;if(fabsf(y-ry)>=SET_ROW_DY*0.5f)continue;
        const auto &r=w.row[i];const auto &row=v.row[r.index];const float half=portable_pc_ui_set_pm_scale()*54.0f;
        if(r.minus.v&&fabsf(x-SET_MINUS_X)<half){act(FGO_MENU_ACT_ROW,r.index,-1,"row");return;}
        if(r.plus.v&&fabsf(x-SET_PLUS_X)<half){act(FGO_MENU_ACT_ROW,r.index,1,"row");return;}
        if(fabsf(x)<520.0f){act(FGO_MENU_ACT_ROW,r.index,row.focused&&row.kind!=FGO_MENU_ROW_INFO?1:0,"row");return;}}
}
/* the pointer while the drawn settings menu is open: kept for the next pass (main thread) */
bool portable_pc_ui_settings_pointer(const fgo_pointer_event *e){
    auto &w=portable_pcui_set;if(portable_pc_ui_mode()!=1)return false;
    if(e->kind==FGO_POINTER_DOWN){w.down=true;w.dx=(float)e->x/65535.0f*1919.0f;w.dy=(float)e->y/65535.0f*1079.0f;}
    return true;
}
/* per pass: the menu's view drawn as the window (and its confirmation). A menu the window cannot show within ~5 s (the
   layouts never became ready) is drawn by the overlay where the backend composites it, otherwise it closes. */
void portable_pc_ui_settings(void *s){
    auto &w=portable_pcui_set;auto &d=portable_pcui_set_dialog;
    fgo_overlay_menu_view v{};const bool ext=overlay()&&fgo_overlay_menu_external(overlay());if(ext)fgo_overlay_get_menu_view(overlay(),&v);
    if(ext&&v.open){
        if(portable_pc_ui_layouts(s)){w.waiting=false;
            if(w.stage==0||w.stage==3){if(w.stage==3)portable_pc_ui_set_release(s);portable_pc_ui_set_open(s);}
            portable_pc_ui_set_content(s,v);
            /* the window's panel is translucent (in battle the scene shows through it): the PC screens under it are hidden */
            portable_pc_ui_set_screens_visible(s,false);w.hid=true;   /* every pass: a rebuilt prompt or notice stays hidden too */
            if(v.confirm){if(d.stage==0||d.stage==3){if(d.stage==3)portable_pc_ui_release(s,d);d.name="pcr_settings_confirm";portable_pc_ui_open(s,d,0x2f,true);}
                fgo_frontend_view_button b[2]={};snprintf(b[0].label,sizeof b[0].label,"Yes");b[0].kind=FGO_VB_OK;b[0].enabled=1;b[0].focused=1;
                snprintf(b[1].label,sizeof b[1].label,"Cancel");b[1].kind=FGO_VB_CANCEL;b[1].enabled=1;
                portable_pc_ui_content(s,d,v.confirm_title,v.confirm_body,nullptr,0,b,2,v.pad_input?"A  Yes      B  Cancel":"Enter  Yes      Esc  Cancel","");}
            else portable_pc_ui_close(s,d);}
        else{if(!w.waiting){w.waiting=true;w.wait_pass=host.passes();}
            else if(host.passes()-w.wait_pass>300){w.waiting=false;
                if(host.layers()){fgo_overlay_set_menu_external(overlay(),0);log("portable.pc_ui settings: the game's layouts are not ready; the overlay draws the menu this time");}
                else{fgo_overlay_close_menu(overlay());log("portable.pc_ui settings: the game's layouts are not ready and this backend has no overlay: the menu closed");}}}
    } else {w.waiting=false;portable_pc_ui_close(s,d);portable_pc_ui_set_close(s);
        if(w.hid){portable_pc_ui_set_screens_visible(s,true);w.hid=false;}
        /* after a fallback to the overlay's drawing, the next opening is the game's window again */
        if(overlay()&&!fgo_overlay_menu_open(overlay())&&!fgo_overlay_menu_external(overlay())&&portable_pc_ui_mode()==1)fgo_overlay_set_menu_external(overlay(),1);}
    portable_pc_ui_set_animate(s);portable_pc_ui_animate(s,d,"settings confirmation");
    if(w.down){w.down=false;if(ext&&v.open)portable_pc_ui_set_hit(s,v,w.dx,w.dy);}
}
bool portable_pc_ui_settings_active(){return portable_pcui_set.stage!=0||portable_pcui_set_dialog.stage!=0;}
void portable_pc_ui_settings_shutdown(void *s){
    auto &w=portable_pcui_set;portable_pc_ui_release(s,portable_pcui_set_dialog);portable_pc_ui_set_release(s);
    if(w.built)log("portable.pc_ui settings at shutdown: windows built %u, released %u, pointer actions %u, cues played %u",w.built,w.released,w.actions,portable_pcui.cues);
}
void portable_pc_ui_seam(void *s){
    auto &u=portable_pcui;
    const int mode=portable_pc_ui_mode();
    if(mode==3){portable_pc_ui_gallery(s);return;}
    if(mode==2){portable_pc_ui_poc(s);return;}
    if(mode!=1||!frontend())return;
    fgo_frontend_get_view(frontend(),&u.view);const auto &v=u.view;
    /* the selector's opaque background covers the original screens a covered Starting panel hides (FGO_PC_UI_COVER=overlay
       keeps the front end's own panel there) */
    const bool cover_overlay=[]{const char *e=getenv("FGO_PC_UI_COVER");return e&&!strcmp(e,"overlay");}();
    const bool want=v.screen!=FGO_VIEW_HIDDEN&&v.native&&!(v.covered&&cover_overlay)&&*host.ready;
    if(want&&portable_pc_ui_layouts(s)){
        const u32 prio=[]{const char *e=getenv("FGO_PC_UI_LAYER");return e?(u32)strtoul(e,nullptr,0):0x2fu;}();
        if(u.screen.stage==0||u.screen.stage==3){if(u.screen.stage==3)portable_pc_ui_release(s,u.screen);u.screen.name="pcr_screen";portable_pc_ui_open(s,u.screen,prio>2?prio-2:prio,false);}
        portable_pc_ui_content(s,u.screen,v.title,v.body,v.row,v.rows,v.button,v.buttons,v.dialog?"":v.hints,v.notice,v.screen);
        if(v.screen==FGO_VIEW_CREATE_NAME)portable_pc_ui_name(s,u.screen,v);else portable_pc_ui_name_release(s);
        if(v.dialog){
            if(u.dialog.stage==0||u.dialog.stage==3){if(u.dialog.stage==3)portable_pc_ui_release(s,u.dialog);u.dialog.name="pcr_dialog";portable_pc_ui_open(s,u.dialog,prio,true);}
            portable_pc_ui_content(s,u.dialog,v.dialog_title,v.dialog_body,nullptr,0,v.dialog_button,v.dialog_buttons,v.hints,"");
        } else portable_pc_ui_close(s,u.dialog);
        if(!u.external){u.external=true;fgo_frontend_set_external(frontend(),1);
            log("portable.pc_ui the PC screens are drawn by the game's am2d windows from now on pass=%u",host.passes());}
    } else {
        if(!v.native&&v.screen!=FGO_VIEW_HIDDEN){   /* a screen the front end draws itself: the windows go at once */
            if(u.dialog.stage)portable_pc_ui_release(s,u.dialog);if(u.screen.stage)portable_pc_ui_release(s,u.screen);}
        else{portable_pc_ui_close(s,u.dialog);portable_pc_ui_close(s,u.screen);}
        if(v.covered&&cover_overlay&&u.external){u.external=false;fgo_frontend_set_external(frontend(),0);}   /* the front end's own cover */
        if(v.screen==FGO_VIEW_HIDDEN&&u.screen.stage==0&&u.dialog.stage==0&&u.ready&&fgo_frontend_get_phase(frontend())==FGO_FRONTEND_IN_GAME&&
           !portable_pc_ui_settings_active()&&!(overlay()&&fgo_overlay_menu_open(overlay())))portable_pc_ui_layouts_free(s);
    }
    if(want&&!u.external&&u.ready){u.external=true;fgo_frontend_set_external(frontend(),1);}
    portable_pc_ui_animate(s,u.screen,"screen");portable_pc_ui_animate(s,u.dialog,"dialog");
    if(u.down){u.down=false;portable_pc_ui_hit(s,u.down_x,u.down_y);}
    portable_pc_ui_settings(s);   /* the in-game settings menu (pc_ui_settings.inc), above the screens */
    portable_pc_ui_cues(s);
}
/* ---- QA: FGO_PC_UI=poc, one test dialog over the PC menu (the first proof of concept, kept as a recipe) */
void portable_pc_ui_poc(void *s){
    auto &u=portable_pcui;
    if(!u.poc_done&&frontend()&&fgo_frontend_get_phase(frontend())==FGO_FRONTEND_MENU&&*host.ready&&portable_pc_ui_layouts(s)){
        u.poc_done=true;u.dialog.name="pcr_poc";portable_pc_ui_open(s,u.dialog,0x20,true);
        fgo_frontend_view_button b[2]={};snprintf(b[0].label,sizeof b[0].label,"OK");b[0].kind=FGO_VB_OK;b[0].enabled=1;b[0].focused=1;
        snprintf(b[1].label,sizeof b[1].label,"Cancel");b[1].kind=FGO_VB_CANCEL;b[1].enabled=1;
        portable_pc_ui_content(s,u.dialog,"PC Rebirth","Fate/Grand Order Arcade on PC. This window is an original am2d window drawn by the game itself.",nullptr,0,b,2,"","");}
    portable_pc_ui_animate(s,u.dialog,"poc");
}
/* QA (FGO_PC_UI=gallery): a grid of AET layers drawn by am2d over the PC menu, to compare the original button and window
   art for the PC screens. FGO_PC_UI_GALLERY="SET:layer:state;..." (state = the image's state index, 8 = the layer itself,
   looping); every cell carries its layer name in the game's font. Nothing is interactive. */
struct PcUiGallery{
    int stage=0;Layout set[4];Scene scene[4];char set_name[4][32]={};int sets=0;u32 load_pass=0;
    struct Cell{int set;char layer[64];u32 state;H node,tr,img,lbl,lbl_tr,lbl_t;} cell[24];int cells=0;
    H root,root_tr;
};
PcUiGallery portable_pcui_gallery;
void portable_pc_ui_gallery(void *s){
    auto &g=portable_pcui_gallery;const u32 frame=host.passes();
    if(g.stage==0){
        if(!frontend()||fgo_frontend_get_phase(frontend())!=FGO_FRONTEND_MENU||!*host.ready)return;
        const char *e=getenv("FGO_PC_UI_GALLERY");
        std::string all=e&&*e?e:"KEY_WIN:btn_ok:4;KEY_WIN:btn_play:4;KEY_WIN:btn_continue:4;KEY_WIN:btn_delete:4;KEY_WIN:btn_cancel_yes:4;KEY_WIN:btn_go:4;"
            "KEY_WIN:btn_next:4;SEL_MAIN_MENU:btn_back:4;SEL_MAIN_MENU:btn_end:4;SEL_GENDER:btn_male:4;GAM_OPTION:btn_option:3";
        size_t at=0;
        while(at<all.size()&&g.cells<24){size_t end=all.find(';',at);if(end==std::string::npos)end=all.size();std::string st=all.substr(at,end-at);at=end+1;
            char sn[32]={},ln[64]={};unsigned state=8;if(sscanf(st.c_str(),"%31[^:]:%63[^:]:%u",sn,ln,&state)<2)continue;
            int si=-1;for(int i=0;i<g.sets;++i)if(!strcmp(g.set_name[i],sn))si=i;
            if(si<0&&g.sets<4){si=g.sets++;snprintf(g.set_name[si],sizeof g.set_name[si],"%s",sn);}
            if(si<0)continue;auto &c=g.cell[g.cells++];c.set=si;snprintf(c.layer,sizeof c.layer,"%s",ln);c.state=state;}
        for(int i=0;i<g.sets;++i)layout_load(s,g.set[i],g.set_name[i]);
        g.load_pass=frame;g.stage=1;
        log("portable.pc_ui gallery: %d cells from %d layouts requested pass=%u",g.cells,g.sets,frame);return;}
    if(g.stage==1){
        for(int i=0;i<g.sets;++i)if(!layout_ready(s,g.set[i])){if(frame-g.load_pass>1800){log("portable.pc_ui gallery: layout %s not ready",g.set_name[i]);g.stage=3;}return;}
        for(int i=0;i<g.sets;++i)scene_of(s,g.set[i],g.scene[i],0);
        node_root(s,g.root);node_name(s,g.root,"pcr_gallery");node_reserve(s,g.root,(u32)g.cells);add_transform(s,g.root,g.root_tr);
        for(int i=0;i<g.cells;++i){auto &c=g.cell[i];const float x=240.0f+(float)(i%4)*480.0f,y=140.0f+(float)(i/4)*240.0f;
            node_child(s,g.root,c.node);node_name(s,c.node,c.layer);add_transform(s,c.node,c.tr);transform_move(c.tr,x,y);
            add_image(s,c.node,c.img);image_bind(s,c.img,g.scene[c.set],c.layer,c.state,true);
            node_child(s,c.node,c.lbl);node_name(s,c.lbl,"label");add_transform(s,c.lbl,c.lbl_tr);transform_move(c.lbl_tr,0.0f,70.0f);
            char text[128];snprintf(text,sizeof text,"%s %s/%u",g.set_name[c.set],c.layer,c.state);add_text(s,c.lbl,c.lbl_t,0x16,text);}
        scene_add(s,g.root,scene_layer(s,2,0x20));g.stage=2;
        log("portable.pc_ui gallery built pass=%u",frame);return;}
}
void portable_pc_ui_shutdown(void *s){
    auto &u=portable_pcui;
    {auto &g=portable_pcui_gallery;if(g.stage==2){scene_remove(s,g.root);
        for(int i=0;i<g.cells;++i){auto &c=g.cell[i];text_release(s,c.lbl_t);transform_release(s,c.lbl_tr);node_release(s,c.lbl);image_release(s,c.img);transform_release(s,c.tr);node_release(s,c.node);}
        transform_release(s,g.root_tr);node_release(s,g.root);for(int i=0;i<g.sets;++i){scene_free(s,g.scene[i]);layout_free(s,g.set[i]);}g.stage=3;
        log("portable.pc_ui gallery released at shutdown");}}
    portable_pc_ui_settings_shutdown(s);portable_pc_ui_release(s,u.dialog);portable_pc_ui_release(s,u.screen);
    portable_pc_ui_layouts_free(s);
    if(u.built)log("portable.pc_ui at shutdown: windows built %u, released %u, contents rebuilt %u, pointer actions %u",u.built,u.released,u.rebuilt,u.pointer_actions);
}
};
extern "C" {
uint32_t fgo_windows_mode(void){return (uint32_t)fgo_windows::portable_pc_ui_mode();}
fgo_windows *fgo_windows_create(const fgo_windows_host *h){return h?new fgo_windows(*h):nullptr;}
void fgo_windows_destroy(fgo_windows *w){delete w;}
void fgo_windows_event(fgo_windows *w,uint32_t event){if(w)w->portable_pc_ui_event(event);}
uint32_t fgo_windows_pointer(fgo_windows *w,uint32_t settings,const fgo_pointer_event *e){return w&&(settings?w->portable_pc_ui_settings_pointer(e):w->portable_pc_ui_pointer(e));}
uint32_t fgo_windows_external(const fgo_windows *w){return w&&w->portable_pcui.external;}
void fgo_windows_pass(fgo_windows *w,void *cpu){if(w)w->portable_pc_ui_seam(cpu);}
void fgo_windows_shutdown(fgo_windows *w,void *cpu){if(w)w->portable_pc_ui_shutdown(cpu);}
}
