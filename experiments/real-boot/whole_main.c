#define _CRT_RAND_S
#include "whole_boot.h"
#include <sys/stat.h>
#include "arcade_storage.h"
#include "profile_store.h"
#include "master_session.h"
#include "host.h"
#include "display_mode.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <stdlib.h>
#ifndef _WIN32
#include <pthread.h>
#ifdef FGO_PS4
int sceRandomGetRandomNumber(void *, size_t); /* libSceRandom: the console's random source (no getrandom on Orbis) */
#else
#include <sys/random.h>
#endif
#endif
/* the separator of host paths built here */
#ifdef _WIN32
#define HOST_SEP "\\"
#else
#define HOST_SEP "/"
#endif
typedef struct {
    fgo_whole_boot_desc desc;
    fgo_whole_boot *guest;
    fgo_whole_boot_stats stats;
    fgo_whole_boot_teardown teardown;
    fgo_status create_status,run_status,destroy_status;
    uint32_t shutdowns;
} boot;
static void diagnostic(void *user,uint32_t severity,const char *message) {
    (void)user;fprintf(stderr,"[%u] %s\n",severity,message);
}
static void startup_result(const char *stage,fgo_status status) {
    fprintf(stderr,"portable.startup stage=%s status=%u before_guest=1\n",stage,status);
    if(status) {
        fgo_host_io_error e={0}; fgo_host_io_error_get(&e);
        if(e.status==status && e.operation[0]) fprintf(stderr,
            "portable.host_io stage=%s status=%u operation=%s native_error=%u exists=%u readable=%u writable=%u path=\"%s\"\n",
            stage,e.status,e.operation,e.native_error,e.exists,e.readable,e.writable,e.path);
    }
}
static fgo_status start_guest(void *user,fgo_runtime *runtime) {
    boot *b=user;b->desc.runtime=runtime;
    b->create_status=fgo_whole_boot_create(&b->desc,&b->guest);
    startup_result("guest-create",b->create_status);
    if(b->create_status){fprintf(stderr,"whole boot creation refused (status %u)\n",b->create_status);return b->create_status;}
    startup_result("guest-enter",FGO_OK);
    b->run_status=fgo_whole_boot_run(b->guest);
    fgo_status snapshot=fgo_whole_boot_snapshot(b->guest,&b->stats);
    return snapshot?snapshot:b->run_status;
}
static fgo_status step_guest(void *user,fgo_runtime *runtime,uint32_t *next) {
    (void)user;(void)runtime;*next=0;return FGO_OK;
}
static void stop_guest(void *user,fgo_runtime *runtime) {
    (void)runtime;boot *b=user;++b->shutdowns;
    if(b->guest){b->destroy_status=fgo_whole_boot_destroy(b->guest,&b->teardown);if(b->teardown.contextReleased)b->guest=NULL;}
}
/* Host capability beneath the versioned two-generation save codec. */
static fgo_status storage_read(void *user,const char *key,void *out,uint64_t capacity,uint64_t *bytes) {
    return fgo_runtime_save_read((fgo_runtime*)user,key,out,capacity,bytes);
}
static fgo_status storage_write(void *user,const char *key,const void *data,uint64_t bytes) {
    return fgo_runtime_save_replace((fgo_runtime*)user,key,data,bytes);
}
static uint64_t service_clock(void *user) { (void)user; return fgo_runtime_monotonic_ns(); }
/* First creation of the local profile only: the local number is random, not derived from the machine. */
static uint64_t profile_entropy(void *user) {
    (void)user;
#ifdef _WIN32
    unsigned a=0,b=0;
    if(rand_s(&a)||rand_s(&b))return 0;
    return (uint64_t)a<<32|b;
#else
    uint64_t v=0;
#ifdef FGO_PS4
    return sceRandomGetRandomNumber(&v,sizeof v)>=0?v:0;
#else
    return getrandom(&v,sizeof v,0)==(ssize_t)sizeof v?v:0;
#endif
#endif
}
#include "../../src/guest/boot/executor/session_text.h"
#ifdef _WIN32
#include <windows.h>
/* FGO_PROCESS_INTEGRITY=medium (development runs, e.g. Vulkan validation): this process lowers its own token's integrity
   label to Medium before any graphics library is loaded. Lowering only removes rights. The Vulkan loader ignores
   VK_ADD_LAYER_PATH at High integrity; started through `runas /trustlevel:0x20000` (Administrators deny-only) the process is
   then a non-administrator at Medium integrity. The outcome is printed; a failure stops the run. */
static int lower_integrity(void) {
    const char *v=getenv("FGO_PROCESS_INTEGRITY");
    if(!v||!*v)return 0;
    if(strcmp(v,"medium")){fprintf(stderr,"FGO_PROCESS_INTEGRITY is medium.\n");return 1;}
    HANDLE tok=NULL;SID_IDENTIFIER_AUTHORITY label=SECURITY_MANDATORY_LABEL_AUTHORITY;PSID sid=NULL;int ok=0;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_ADJUST_DEFAULT|TOKEN_QUERY,&tok)&&
       AllocateAndInitializeSid(&label,1,SECURITY_MANDATORY_MEDIUM_RID,0,0,0,0,0,0,0,&sid)){
        TOKEN_MANDATORY_LABEL tml;tml.Label.Attributes=SE_GROUP_INTEGRITY;tml.Label.Sid=sid;
        ok=SetTokenInformation(tok,TokenIntegrityLevel,&tml,(DWORD)(sizeof tml+GetLengthSid(sid)))!=0;}
    BOOL admin=FALSE;SID_IDENTIFIER_AUTHORITY nt=SECURITY_NT_AUTHORITY;PSID admins=NULL;
    if(AllocateAndInitializeSid(&nt,2,SECURITY_BUILTIN_DOMAIN_RID,DOMAIN_ALIAS_RID_ADMINS,0,0,0,0,0,0,&admins)){CheckTokenMembership(NULL,admins,&admin);FreeSid(admins);}
    fprintf(stderr,"process integrity lowered to Medium: %s; Administrators group %s\n",ok?"yes":"FAILED",admin?"ACTIVE":"not active");
    if(sid)FreeSid(sid);if(tok)CloseHandle(tok);
    return ok?0:1;
}
#else
static int lower_integrity(void) { return 0; }
#endif
#include "settings_store.h"
#include "../../src/guest/host_image.h"
#include "fgo_host.h"
static int run(int argc,char **argv) {
    if(lower_integrity())return 2;
    if(argc!=6 || (strcmp(argv[1],"real")&&strcmp(argv[1],"real-standalone")&&strcmp(argv[1],"diagnostic-cabinet-skip")&&strcmp(argv[1],"portable")) ||
       (strcmp(argv[2],"headless")&&strcmp(argv[2],"gl")&&strcmp(argv[2],"vk")&&strcmp(argv[2],"vulkan"))) {
        fprintf(stderr,"usage: runtime-diagnostic-boot real|real-standalone|diagnostic-cabinet-skip|portable headless|gl|vk|vulkan work-image owned-data owned-output\n");return 2;
    }
#ifdef _WIN32
    if(fgo_guest_host_hold()){
        MEMORY_BASIC_INFORMATION m={0};char name[MAX_PATH]="";VirtualQuery((void *)(uintptr_t)0x140000000,&m,sizeof m);
        if(m.Type==MEM_IMAGE&&m.AllocationBase)GetModuleFileNameA((HMODULE)m.AllocationBase,name,sizeof name);
        fprintf(stderr,"the game's place in memory is not free: base %p, %llu bytes, state 0x%lx, type 0x%lx %s\n",m.AllocationBase,(unsigned long long)m.RegionSize,m.State,m.Type,name);
    }
#endif
    const int portable_profile=!strcmp(argv[1],"portable");
    /* In-game settings (src/runtime/overlay/settings_store.h): a restart trial whose previous start never reached a steady
       state is rolled back before anything reads its environment; the overlay shows the notice. */
    if(portable_profile){char note[256];if(fgo_settings_boot_guard(getenv("FGO_SETTINGS_FILE"),getenv("FGO_LAUNCHER_CONFIG"),note,sizeof note)){
        fprintf(stderr,"portable.settings %s\n",note);fgo_host_setenv("FGO_INGAME_NOTICE",note);}}
    /* PC Rebirth V0.3: the graphics values the runtime applies itself (upscaler, FSR 1 sharpness, VSync), where neither the
       launcher nor a script set the variable already */
    /* V0.3.2 recovery: FGO_GRAPHICS_SAFE=1 starts with the platform's default output, renderer scaling and no upscaler, for this
       start only (the settings file and every Master save stay as they are; the menu then shows the saved values to change) */
    const char *safe=getenv("FGO_GRAPHICS_SAFE");const int graphics_safe=portable_profile&&safe&&!strcmp(safe,"1");
    if(graphics_safe){static const char *const vars[]={"FGO_RENDER_MODE","FGO_VK_UPSCALER","FGO_UPSCALER_QUALITY","FGO_VK_UPSCALER_SHARPNESS","FGO_VK_SCALER",
            "FGO_VK_FSR_SHARPNESS","FGO_HIGH_FPS","FGO_VK_PRESENT","FGO_RENDER_SCALE","FGO_TAA_SWITCH"};
        for(unsigned i=0;i<sizeof vars/sizeof vars[0];++i)fgo_host_unsetenv(vars[i]);
        fprintf(stderr,"portable.settings FGO_GRAPHICS_SAFE=1: graphics start with the platform defaults (settings file not read for graphics, nothing changed)\n");
        fgo_host_setenv("FGO_INGAME_NOTICE","Safe graphics start: the saved graphics settings were not applied this time.");}
    if(portable_profile&&!graphics_safe&&getenv("FGO_SETTINGS_FILE")&&*getenv("FGO_SETTINGS_FILE")){fgo_settings st;fgo_settings_load(&st,getenv("FGO_SETTINGS_FILE"),NULL);fgo_settings_environment(&st,1);}
    /* PORTABLE renders with the OpenGL executor (gl) or the Vulkan renderer (vulkan); "vk" is the frozen fixture backend. */
    if(portable_profile&&strcmp(argv[2],"gl")&&strcmp(argv[2],"vulkan")){fprintf(stderr,"PORTABLE renders with gl or vulkan.\n");return 2;}
    boot b={0};b.desc.version=2;const int standalone=!strcmp(argv[1],"real-standalone")||portable_profile;
    if(portable_profile){const char *fixture=getenv("FGO_PORTABLE_OWNED_CLICK");
        if(fixture&&strcmp(fixture,"0")&&strcmp(fixture,"1")){fprintf(stderr,"FGO_PORTABLE_OWNED_CLICK is an owned input fixture flag0/1.\n");return 2;}
        b.desc.portable_owned_click_fixture=fixture&&!strcmp(fixture,"1");
        const char *terms=getenv("FGO_PORTABLE_OWNED_TERMS");b.desc.portable_owned_terms_fixture=terms&&!strcmp(terms,"1");
        const char *returning=getenv("FGO_PORTABLE_OWNED_RETURNING");
        if(returning&&strcmp(returning,"0")&&strcmp(returning,"1")){fprintf(stderr,"FGO_PORTABLE_OWNED_RETURNING must be 0 or 1.\n");return 2;}
        b.desc.portable_owned_returning_fixture=returning&&!strcmp(returning,"1");
        if(b.desc.portable_owned_returning_fixture&&b.desc.portable_owned_terms_fixture){fprintf(stderr,"Fresh and returning input fixtures are mutually exclusive.\n");return 2;}}
    /* Native gameplay input (PORTABLE). FGO_INPUT_CONFIG=<file>: key and gamepad bindings (syntax in game_input.h; the
       defaults apply to every name the file does not set). FGO_GAMEPAD=auto|sdl3|xinput|none: gamepad backend (auto = SDL3 when
       built in, else XInput; a backend asked for by name that is not available is an error, not a silent fallback; the platform's
       default). FGO_PORTABLE_PLAY=1: developer play session, the window asks for the foreground and keyboard focus.
       FGO_PORTABLE_OWNED_BATTLE=1: the labelled tutorial validation script (uses a controlled gamepad stand-in). */
    static fgo_game_bindings bindings;fgo_gamepad *gamepad=NULL;
    if(portable_profile){
        const char *config=getenv("FGO_INPUT_CONFIG");
        if(config&&*config){
            static char text[16384];FILE *file=fopen(config,"rb");
            if(!file){fprintf(stderr,"FGO_INPUT_CONFIG: cannot open \"%s\".\n",config);return 2;}
            const size_t bytes=fread(text,1,sizeof text,file);const int more=!feof(file);fclose(file);
            if(more){fprintf(stderr,"FGO_INPUT_CONFIG: file larger than %u bytes.\n",(unsigned)sizeof text);return 2;}
            char reason[160];fgo_game_bindings_default(&bindings);
            if(fgo_game_bindings_parse(&bindings,text,bytes,reason,sizeof reason)){fprintf(stderr,"FGO_INPUT_CONFIG \"%s\": %s.\n",config,reason);return 2;}
            b.desc.portable_bindings=&bindings;
        }
        const char *play=getenv("FGO_PORTABLE_PLAY"),*battle=getenv("FGO_PORTABLE_OWNED_BATTLE"),*pad=getenv("FGO_GAMEPAD");
        if((play&&strcmp(play,"0")&&strcmp(play,"1"))||(battle&&strcmp(battle,"0")&&strcmp(battle,"1"))){fprintf(stderr,"FGO_PORTABLE_PLAY and FGO_PORTABLE_OWNED_BATTLE are 0 or 1.\n");return 2;}
        if(pad&&strcmp(pad,"auto")&&strcmp(pad,"none")&&strcmp(pad,"sdl3")&&strcmp(pad,"xinput")){fprintf(stderr,"FGO_GAMEPAD is auto, sdl3, xinput or none.\n");return 2;}
        b.desc.portable_play=play&&!strcmp(play,"1");b.desc.portable_owned_battle_fixture=battle&&!strcmp(battle,"1");
        if(b.desc.portable_play&&b.desc.portable_owned_battle_fixture){fprintf(stderr,"A play session and the battle validation fixture are mutually exclusive.\n");return 2;}
        if((b.desc.portable_owned_battle_fixture?fgo_gamepad_create_controlled(&gamepad):fgo_gamepad_create_named(pad?pad:"auto",&gamepad))){
            fprintf(stderr,"gamepad backend \"%s\" unavailable%s.\n",pad?pad:"auto",pad&&!strcmp(pad,"sdl3")&&!fgo_gamepad_sdl3_available()?" (this build has no SDL3: scripts/fetch-sdl3.sh, then configure with FGO_SDL3_ROOT)":"");return 2;}
        b.desc.portable_gamepad=gamepad;
    }
    if(portable_profile)b.desc.portable_capabilities=(fgo_portable_capabilities){FGO_PORTABLE_CAPABILITIES_VERSION,FGO_PORTABLE_CAPABILITIES_PROFILE};
    b.desc.mode=portable_profile?FGO_WHOLE_BOOT_PORTABLE:!strcmp(argv[1],"diagnostic-cabinet-skip")?FGO_WHOLE_BOOT_DIAGNOSTIC:FGO_WHOLE_BOOT_REAL;
    /* Validate explicit owned settings before allocating runtime/service owners.
       An absent setting stays unconfigured; no daemon default is inferred. */
    fgo_credit_configuration credit_configuration={0};
    if(standalone&&!portable_profile){const char *credit=getenv("FGO_STANDALONE_COIN_TO_CREDIT");
        if(credit){
            if(strcmp(credit,"1")&&strcmp(credit,"2")){fprintf(stderr,"FGO_STANDALONE_COIN_TO_CREDIT must be 1 or 2 (free play off).\n");return 2;}
            credit_configuration=(fgo_credit_configuration){1,credit[0]=='1'?1u:2u,0};
        }
    }
    /* PORTABLE operator configuration: free play. A PC installation is its own
       operator and has no coin mechanism; the original's own credit setting for that is freePlay, which its credit display
       ("FREE PLAY") and its GP window (free-play layout) honour by themselves. Only the cabinet's local credit unit is
       concerned: the ALL.Net accounting, electronic money and Aime payment units stay absent, no credit or GP value is
       written and no game state is selected. coinToCredit is the neutral 1 (no coin ever arrives); the unit cost of a game is
       1 credit, which makes the original GP window offer its 300 / 900 / 1500 GP for its 1 / 3 / 5 unit options.
       FGO_PORTABLE_FREE_PLAY=0 keeps the credit unit unconfigured. */
    uint32_t portable_free_play=0;
    if(portable_profile){const char *fp=getenv("FGO_PORTABLE_FREE_PLAY");
        if(fp&&strcmp(fp,"0")&&strcmp(fp,"1")){fprintf(stderr,"FGO_PORTABLE_FREE_PLAY is 0 or 1.\n");return 2;}
        portable_free_play=!fp||!strcmp(fp,"1");
        if(portable_free_play)credit_configuration=(fgo_credit_configuration){1,1,1,1};
    }
    b.desc.work_image_utf8=argv[3];b.desc.owned_output_utf8=argv[5];b.desc.timeout_ns=UINT64_C(60000000000);
    /* Longer diagnostic sessions: FGO_BOOT_SECONDS=<10..3600>. A play session lasts until its window is closed, at most
       twelve hours, unless FGO_BOOT_SECONDS (then up to 43200) says otherwise. */
    if(b.desc.portable_play)b.desc.timeout_ns=UINT64_C(43200)*UINT64_C(1000000000);
    {const char *seconds=getenv("FGO_BOOT_SECONDS");long value=seconds?strtol(seconds,NULL,10):0;if(value>=10&&value<=(b.desc.portable_play?43200:3600))b.desc.timeout_ns=(uint64_t)value*UINT64_C(1000000000);}
    fgo_runtime_desc rd={0};rd.data_root_utf8=argv[4];rd.writable_root_utf8=argv[5];rd.startup_timeout_ns=UINT64_C(10000000000);rd.diagnostics=(fgo_diagnostics){diagnostic,NULL};
    fgo_status status=fgo_runtime_config_load(argv[4],"runtime.cfg",&rd.config);if(status){startup_result("runtime-config",status);return 1;}
    /* Original render modes only; the guest receives its matching original
       command-line option via the boot display, independently of window pixels. */
    const char *mode_request=getenv("FGO_RENDER_MODE");
    const uint32_t mode_default=!mode_request||!*mode_request;
#ifdef _WIN32
    if(!mode_request||!*mode_request)mode_request="hdtv1080"; /* existing Windows default */
#else
    if(!mode_request||!*mode_request)mode_request="auto";
#endif
    uint32_t display_w=0,display_h=0;fgo_status probe_status=FGO_UNAVAILABLE;
    if(!strcmp(mode_request,"auto")&&!strcmp(argv[2],"vulkan"))probe_status=fgo_display_pixels(&display_w,&display_h);
    fgo_render_mode mode;
    if(fgo_render_mode_select(mode_request,display_w,display_h,&mode)){
        fprintf(stderr,"FGO_RENDER_MODE: expected auto, hdtv720, wxga3, hdtv1080, wqhd or uhd.\n");return 2;}
    /* V0.3.2: OpenGL presents the frame at its own size (no scaled presentation): an output larger than the display (a
       2560x1440 / 3840x2160 setting saved under Vulkan) would leave part of the picture off the screen, so OpenGL starts
       with the original mode that fits instead; Vulkan renders it at full size and shows it scaled */
    if(!strcmp(argv[2],"gl")&&mode.width>1920){
        uint32_t dw=0,dh=0;
        if(!fgo_display_pixels(&dw,&dh)&&(mode.width>dw||mode.height>dh)){
            fprintf(stderr,"[fgo.display] stage=mode requested=%s exceeds the display %ux%u under OpenGL (no scaled presentation): the original mode that fits is used\n",mode.name,dw,dh);
            fgo_render_mode_select("auto",dw,dh,&mode);}}
    const uint32_t render_w=mode.width,render_h=mode.height;
    fprintf(stderr,"[fgo.display] stage=mode requested=%s selected=%s source=%s display_pixels=%ux%u probe_status=%u\n",
        mode_request,mode.name,strcmp(mode_request,"auto")?(mode_default?"default":"explicit"):probe_status?"fallback":"auto",display_w,display_h,probe_status);
    rd.config.width=render_w;rd.config.height=render_h;
    rd.config.backend=!strcmp(argv[2],"gl")?1:!strcmp(argv[2],"vk")?2:!strcmp(argv[2],"vulkan")?3:0;
    if(b.desc.mode==FGO_WHOLE_BOOT_REAL&&rd.config.backend&&!standalone){fprintf(stderr,"Real unavailable-provider run uses headless host only.\n");return 2;}
    /* PORTABLE Master slot (FGO_PORTABLE_PROFILE_DIR=<absolute slot directory>, profile_store.h): the Master's records
       (master.local, profile.local, issue.local) are read and written in that slot, not in this session's output
       directory, and the slot's writer lock is held for the life of the process. Without the variable the records
       stay in the session's own cabinet store, as before. The slot must exist; the game never creates one. The lock
       is taken before the runtime (window, devices) is created: a slot that is in use starts nothing. */
    fgo_profile_lock *slot_lock=NULL;fgo_profile_storage *slot_store=NULL;fgo_arcade_storage slot_storage={0};
    const char *slot_dir=portable_profile?getenv("FGO_PORTABLE_PROFILE_DIR"):NULL;if(slot_dir&&!*slot_dir)slot_dir=NULL;
    if(slot_dir){
        fgo_status ls=fgo_profile_lock_acquire(slot_dir,&slot_lock);
        startup_result("profile-lock",ls);
        if(ls==FGO_UNAVAILABLE){fprintf(stderr,"profile slot in use: another process holds the lock of \"%s\". No save was touched.\n",slot_dir);return 4;}
        if(ls){fprintf(stderr,"FGO_PORTABLE_PROFILE_DIR: \"%s\" is not an existing slot directory given as an absolute path (status %u).\n",slot_dir,ls);return 2;}
        ls=fgo_profile_storage_open(slot_dir,&slot_store,&slot_storage);
        if(ls){fprintf(stderr,"profile slot \"%s\": the save store cannot be opened (status %u).\n",slot_dir,ls);fgo_profile_lock_release(slot_lock);return 2;}
        fprintf(stderr,"profile slot: Master records in \"%s\" (writer lock held)\n",slot_dir);
    }
    /* PC front end (PC Rebirth, src/runtime/frontend): FGO_PORTABLE_PROFILES_ROOT=<absolute Master slots root> WITHOUT
       FGO_PORTABLE_PROFILE_DIR starts the game with no Master; the in-game main menu lists the slots of that root, binds the
       one the player chooses for a session (lock, session backup, save store, reader identity) and releases it when the
       original game returns to its attract mode. FGO_PC_FRONTEND=0 turns it off. The screens are drawn by the game's own am2d
       windows (any backend); FGO_PC_UI=overlay draws them with the in-game overlay's compositor instead, which only the Vulkan
       renderer has. */
    const char *profiles_root=portable_profile&&!slot_dir?getenv("FGO_PORTABLE_PROFILES_ROOT"):NULL;if(profiles_root&&!*profiles_root)profiles_root=NULL;
    {const char *fe=getenv("FGO_PC_FRONTEND");if(fe&&strcmp(fe,"0")&&strcmp(fe,"1")){fprintf(stderr,"FGO_PC_FRONTEND is 0 or 1.\n");return 2;}if(fe&&!strcmp(fe,"0"))profiles_root=NULL;}
    if(profiles_root){
        {const char *ui=getenv("FGO_PC_UI");
         if(strcmp(argv[2],"vulkan")&&ui&&!strcmp(ui,"overlay")){fprintf(stderr,"FGO_PC_UI=overlay needs the Vulkan renderer (backend vulkan): its compositor draws that menu.\n");return 2;}}
        if(getenv("FGO_PORTABLE_OWNED_TERMS")||getenv("FGO_PORTABLE_OWNED_RETURNING")){
            const char *t=getenv("FGO_PORTABLE_OWNED_TERMS"),*r=getenv("FGO_PORTABLE_OWNED_RETURNING");
            if((t&&!strcmp(t,"1"))||(r&&!strcmp(r,"1"))){fprintf(stderr,"The PC front end does not combine with the registration / returning test fixtures.\n");return 2;}}
        fgo_status rs=fgo_host_directory(profiles_root,1);
        if(rs){fprintf(stderr,"FGO_PORTABLE_PROFILES_ROOT: \"%s\" is not an absolute directory that can be created (status %u).\n",profiles_root,rs);return 2;}
        fprintf(stderr,"PC front end: Master slots in \"%s\"; no Master is bound until the player chooses one\n",profiles_root);
    }
    fgo_runtime *runtime=NULL;status=fgo_runtime_create(&rd,&runtime);startup_result("runtime-create",status);
    if(status){fgo_profile_storage_close(slot_store);fgo_profile_lock_release(slot_lock);fgo_gamepad_destroy(gamepad);return 1;}
    fgo_arcade_durable_storage *save_store=NULL;char lan_text[40]="offline";
    fgo_local_profile *profile=NULL;fgo_local_reader *reader=NULL;fgo_master_session *master_session=NULL;
    fgo_cabinet_service_desc cd={1,FGO_CABINET_UNSUPPORTED_PROVIDER,NULL};
    status=fgo_cabinet_service_create(&cd,&b.desc.cabinet);
    /* real-standalone: the owned in-process cabinet service. Player count and display are the
       ordinary values of this title's set-up (config.json common.max_player, the render mode
       this run requests, FGO_RENDER_MODE: a cabinet's display and touch panel match its mode); the boot clock is this process's own monotonic time. No identity,
       authentication or licensing value is supplied. */
    if(!status&&standalone){
        fgo_arcade_storage storage={0};
        fgo_arcade_durable_desc sd={FGO_ARCADE_DURABLE_VERSION,1,"cabinet",0,{FGO_ARCADE_DURABLE_VERSION,runtime,storage_read,storage_write}};
        status=fgo_arcade_durable_create(&sd,&save_store,&storage);
        startup_result("cabinet-store",status);
        /* Cabinet LAN set-up: the cabinet's address on the in-process virtual segment, as
           "a.b.c.d/n" (a private host address). "offline": no interface at all, the former
           behaviour. Nothing here names a server, a gateway or a credential. */
        const char *lan=portable_profile?"offline":getenv("FGO_STANDALONE_LAN");if(!lan||!*lan)lan="192.168.92.11/24";
        fgo_network_state_desc nd={FGO_NETWORK_STATE_VERSION,FGO_NETWORK_OFFLINE,NULL};
        if(strcmp(lan,"offline")){nd.mode=FGO_NETWORK_VIRTUAL_CONFIGURED;
            fgo_network_state checked;if(fgo_network_state_parse_lan(lan,nd.lan_address,&nd.lan_prefix_bits)||fgo_network_state_configure(&nd,&checked)){
                fprintf(stderr,"FGO_STANDALONE_LAN is offline or a private host address a.b.c.d/n.\n");return 2;}}
        snprintf(lan_text,sizeof lan_text,"%s",lan);
        if(!status){fgo_arcade_local_desc ad={FGO_ARCADE_SERVICE_VERSION,fgo_runtime_monotonic_ns()|1,1,"","SDEJ",render_w,render_h,storage,service_clock,NULL};ad.network=nd;
            ad.credit_configuration=credit_configuration;ad.local_play_session=portable_profile?1u:0u;ad.local_free_play=portable_free_play;
            status=fgo_arcade_local_create(&ad,&b.desc.arcade);
            if(!status&&portable_profile)b.desc.portable_master_storage=slot_store?slot_storage:storage;}
        /* Cabinet set-up: a standalone installation is one cabinet, a main unit. "saved" keeps
           whatever the game's settings file says (without one: the game's default, satellite). */
        const char *startup=getenv("FGO_STANDALONE_STARTUP_MODE");
        if(startup&&strcmp(startup,"main")&&strcmp(startup,"saved")){fprintf(stderr,"FGO_STANDALONE_STARTUP_MODE is main or saved.\n");return 2;}
        b.desc.cabinet_startup_mode=portable_profile||(startup&&!strcmp(startup,"saved"))?FGO_WHOLE_BOOT_STARTUP_SAVED:FGO_WHOLE_BOOT_STARTUP_MAIN_UNIT;
        /* PORTABLE local profile: one locally owned profile stored beside the cabinet records and presented by a
           virtual card reader. FGO_PORTABLE_LOCAL_PROFILE=off keeps the null reader (no card ever comes);
           FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS (default 3000) is the time from the start of a poll to the presentation. */
        const char *lp=portable_profile?getenv("FGO_PORTABLE_LOCAL_PROFILE"):NULL;
        if(lp&&strcmp(lp,"off")&&strcmp(lp,"auto")){fprintf(stderr,"FGO_PORTABLE_LOCAL_PROFILE is auto or off.\n");return 2;}
        if(!status&&portable_profile&&profiles_root){
            /* the PC front end: an unbound reader (the card-read screen waits until the menu binds a Master) and the
               session service's forwarding store; the reader presents a bound Master after FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS
               (default 300 ms: the player already chose) */
            const char *delay=getenv("FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS");long ms=delay?strtol(delay,NULL,10):300;
            if(ms<0||ms>600000){fprintf(stderr,"FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS is 0..600000.\n");return 2;}
            fgo_local_reader_policy policy={1,(uint64_t)ms*UINT64_C(1000000)};
            status=fgo_local_reader_create_unbound(&policy,&reader);
            if(!status){fgo_master_session_desc md={FGO_MASTER_SESSION_VERSION,profiles_root,reader,profile_entropy,NULL};fgo_arcade_storage forward={0};
                status=fgo_master_session_create(&md,&master_session,&forward);
                if(!status){b.desc.portable_master_storage=forward;b.desc.portable_master_session=master_session;}}
            startup_result("pc-frontend",status);
            if(!status){b.desc.portable_reader=reader;const char *ls=getenv("FGO_PORTABLE_LOCAL_SUMMON");b.desc.portable_local_summon=ls&&!strcmp(ls,"1");b.desc.portable_local_seed=0;}
            if(status)fprintf(stderr,"PC front end unavailable: status %u\n",status);
        }
        else if(!status&&portable_profile&&(!lp||!strcmp(lp,"auto"))){
            const char *delay=getenv("FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS");long ms=delay?strtol(delay,NULL,10):3000;
            if(ms<0||ms>600000){fprintf(stderr,"FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS is 0..600000.\n");return 2;}
            fgo_local_profile_desc pd={FGO_LOCAL_PROFILE_VERSION,slot_store?slot_storage:storage,profile_entropy,NULL};
            fgo_local_identity who;fgo_local_reader_policy policy={1,(uint64_t)ms*UINT64_C(1000000)};
            status=fgo_local_profile_open(&pd,&profile);
            startup_result("profile-open",status);
            if(!status)status=fgo_local_profile_identity(profile,&who);
            if(!status)status=fgo_local_reader_create(&who,&policy,&reader);
            if(!status)b.desc.portable_reader=reader;
            if(!status){const char *ls=getenv("FGO_PORTABLE_LOCAL_SUMMON");b.desc.portable_local_summon=ls&&!strcmp(ls,"1");b.desc.portable_local_seed=who.profile_id;}
            if(status)fprintf(stderr,"local profile unavailable: status %u\n",status);
        }
    }
    if(!status&&standalone){
        /* Honest neutral virtual devices: no pressed inputs, no deck/card.
           Future input/profile providers publish subsequent owned snapshots. */
        fgo_input_snapshot input={0};input.sequence=1;
        fgo_deck_snapshot deck={0};deck.sequence=1;
        status=fgo_input_feed(fgo_runtime_input(runtime),&input);
        if(!status)status=fgo_deck_publish(fgo_runtime_deck(runtime),&deck);
        if(!status){fgo_device_service_desc dd={1,portable_profile?(1u<<FGO_VIRTUAL_TOUCH):FGO_DEVICE_ALL_MASK,render_w,render_h,UINT64_MAX,fgo_runtime_input(runtime),fgo_runtime_deck(runtime),NULL,NULL,NULL};status=fgo_device_service_create(&dd,&b.desc.devices);}
    }
    if(!status){status=fgo_runtime_start(runtime);for(unsigned i=0;status==FGO_UNAVAILABLE&&i<16;++i)status=fgo_runtime_poll(runtime);startup_result("runtime-start",status);}
    char roots[3][4096];const char *names[]={"state","cache","log"};
    for(unsigned i=0;i<3;++i)snprintf(roots[i],sizeof roots[i],"%s/%s",argv[5],names[i]);
    char data[4096];snprintf(data,sizeof data,"%s",argv[3]);char *last=strrchr(data,'\\'),*slash=strrchr(data,'/');if(slash&&(!last||slash>last))last=slash;if(!last)status=FGO_INVALID;else *last=0;
    /* Language (language_pack.h): FGO_LANGUAGE=ja (default: the game's own text) or en. English needs a pack
       directory laid out like the game directory: FGO_LANGUAGE_PACK, by default the installation's own Localization/en-fgoac
       (where FGOAC scooby's English patch keeps its files). The pack is only read. */
    static char language_pack[4096];const char *pack_dir=NULL;
    {const char *language=getenv("FGO_LANGUAGE");
     if(language&&*language&&strcmp(language,"ja")&&strcmp(language,"en")){fprintf(stderr,"FGO_LANGUAGE is ja or en.\n");status=FGO_INVALID;}
     else if(language&&!strcmp(language,"en")){
        if(!portable_profile){fprintf(stderr,"FGO_LANGUAGE=en is a PORTABLE option.\n");status=FGO_INVALID;}
        else{const char *chosen=getenv("FGO_LANGUAGE_PACK");
            if(chosen&&*chosen)snprintf(language_pack,sizeof language_pack,"%s",chosen);else snprintf(language_pack,sizeof language_pack,"%s" HOST_SEP "Localization" HOST_SEP "en-fgoac",data);
            char rom[4200];snprintf(rom,sizeof rom,"%s" HOST_SEP "rom",language_pack);
#ifdef _WIN32
            struct _stat64 rom_info;
            if(_stat64(rom,&rom_info)||!(rom_info.st_mode&_S_IFDIR)){
#else
            struct stat rom_info;
            if(stat(rom,&rom_info)||!S_ISDIR(rom_info.st_mode)){
#endif
                fprintf(stderr,"FGO_LANGUAGE=en: no language pack at \"%s\" (a directory with rom\\ inside is expected; set FGO_LANGUAGE_PACK).\n",language_pack);status=FGO_INVALID;}
            else{pack_dir=language_pack;fprintf(stderr,"language: English pack \"%s\" (rom files and executable text; voices stay the original Japanese)\n",language_pack);}}}}
    b.desc.portable_language_pack=pack_dir;
    /* the guest's own application directory: on Windows the installation's real path; elsewhere a Windows-form name the
       guest is given for it (FGO_GUEST_APP_ROOT, default C:\FGOA\App), its files served from the game directory */
#ifdef _WIN32
    const char *guest_app=data;
#else
    const char *guest_app=getenv("FGO_GUEST_APP_ROOT");if(!guest_app||!*guest_app)guest_app="C:\\FGOA\\App";
#endif
    fgo_boot_files_desc fd={data,roots[0],roots[1],roots[2],guest_app,pack_dir};
    /* FGO_LANGUAGE_FONT=game (default) | pack: an English pack's rom/font/SEGA_Skip-B.ttf is a different typeface (Source Han
       Serif) under the game's file name; by default the game keeps its own font (it has every glyph the pack's text needs:) */
    {const char *lf=getenv("FGO_LANGUAGE_FONT");fd.language_keeps_game_font=!(lf&&!strcmp(lf,"pack"));
     if(pack_dir)fprintf(stderr,"language: %s\n",fd.language_keeps_game_font?"the game's own font (SEGA-Skip B) is kept; FGO_LANGUAGE_FONT=pack uses the pack's":"the pack's font is used (FGO_LANGUAGE_FONT=pack)");}
    /* FGO_LANGUAGE_KEEP: a file naming the pack's files that were not made for this copy of the game (the launcher compares
       them with the pack's fgoac-overrides.json); the game's own are used for those. */
    static char kept[65536];
    {const char *list=getenv("FGO_LANGUAGE_KEEP");FILE *in=pack_dir&&list&&*list?fopen(list,"rb"):NULL;
     if(in){const size_t n=fread(kept,1,sizeof kept-1,in);kept[n]=0;fclose(in);fd.language_kept_utf8=kept;
        fprintf(stderr,"language: the game's own file is kept for the names in \"%s\"\n",list);}}
    if(!status){status=fgo_boot_files_create(&fd,&b.desc.files);startup_result("file-provider",status);}
    if(!status&&rd.config.backend){
        fgo_surface_info info={0};fgo_status surface_status=fgo_device_surface_info(fgo_runtime_graphics(runtime),&info);
        fgo_boot_display_desc dd={1,runtime,render_w,render_h,FGO_BOOT_DISPLAY_WINDOWED};status=fgo_boot_display_create(&dd,&b.desc.display);
        fprintf(stderr,"[fgo.display] stage=boot status=%u surface_status=%u backend=%u render=%ux%u pixels=%ux%u scaled=%u presentable=%u windowed=%u\n",
            status,surface_status,info.backend,info.render_width,info.render_height,info.client_width,info.client_height,info.scaled_presentation,info.presentable,info.windowed);
        startup_result("boot-display",status);
        if(status)fprintf(stderr,"boot display %ux%u unavailable (status %u); see measured display diagnostics above\n",render_w,render_h,status);}
    uint32_t steps=0;fgo_core_api api={1,&b,start_guest,step_guest,stop_guest};
    if(!status)status=fgo_runtime_execute(runtime,&api,1,&steps);
    uint32_t owners_released=!b.guest;
    if(owners_released&&b.desc.display){if(fgo_boot_display_destroy(b.desc.display))owners_released=0;else b.desc.display=NULL;}
    if(owners_released&&b.desc.files){if(fgo_boot_files_destroy(b.desc.files))owners_released=0;else b.desc.files=NULL;}
    if(owners_released&&b.desc.cabinet){if(fgo_cabinet_service_destroy(b.desc.cabinet))owners_released=0;else b.desc.cabinet=NULL;}
    fgo_arcade_service_stats arcade_stats={0};if(b.desc.arcade)fgo_arcade_service_stats_get(b.desc.arcade,&arcade_stats);
    fgo_arcade_lan_install lan_final={0,0,0,FGO_ARCADE_LAN_COUNT_PENDING};
    if(b.desc.arcade){fgo_arcade_machine final_machine;memset(&final_machine,0,sizeof final_machine);if(!fgo_arcade_service_machine(b.desc.arcade,&final_machine))lan_final=final_machine.lan_install;}
    fgo_device_service_stats device_stats={0};uint32_t device_ready_mask=0;
    if(b.desc.devices){fgo_device_service_stats_get(b.desc.devices,&device_stats);for(unsigned i=0;i<FGO_VIRTUAL_DEVICE_COUNT;++i){fgo_device_status ds={0};if(!fgo_device_service_status(b.desc.devices,i,&ds)&&ds.state==FGO_DEVICE_READY)device_ready_mask|=1u<<i;}}
    if(owners_released&&b.desc.devices){if(fgo_device_service_destroy(b.desc.devices))owners_released=0;else b.desc.devices=NULL;}
    if(owners_released&&b.desc.arcade){if(fgo_arcade_service_destroy(b.desc.arcade))owners_released=0;else b.desc.arcade=NULL;}
    fgo_local_reader_stats reader_stats={0};if(reader)fgo_local_reader_stats_get(reader,&reader_stats);
    /* a session still bound when the game closes (Exit / Quit during a session): its play time is recorded, then the slot released */
    if(owners_released&&master_session){fgo_master_session_unbind(master_session,fgo_runtime_monotonic_ns());fgo_master_session_destroy(master_session);master_session=NULL;b.desc.portable_master_session=NULL;}
    if(owners_released){if(reader)fgo_local_reader_destroy(reader);reader=NULL;b.desc.portable_reader=NULL;if(profile)fgo_local_profile_close(profile);profile=NULL;}
    if(owners_released&&gamepad){fgo_gamepad_destroy(gamepad);gamepad=NULL;b.desc.portable_gamepad=NULL;}
    fgo_arcade_durable_stats save_stats={0};if(save_store)fgo_arcade_durable_stats_get(save_store,&save_stats);
    if(owners_released&&save_store){if(fgo_arcade_durable_destroy(save_store))owners_released=0;else save_store=NULL;}
    fgo_arcade_durable_stats slot_stats={0};if(slot_store)fgo_profile_storage_stats(slot_store,&slot_stats);
    if(owners_released&&slot_store){fgo_profile_storage_close(slot_store);slot_store=NULL;}
    if(owners_released&&slot_lock){fgo_profile_lock_release(slot_lock);slot_lock=NULL;}
    if(slot_dir)fprintf(stderr,"profile slot: %" PRIu64 " record reads, %" PRIu64 " writes committed, %" PRIu64 " recovered from the older generation, %" PRIu64 " host errors\n",
        slot_stats.reads,slot_stats.committed,slot_stats.recovered,slot_stats.host_errors);
    fgo_status stopped=owners_released?fgo_runtime_stop(runtime):FGO_UNAVAILABLE;
    /* the renderer in use: a Vulkan session that fell back to OpenGL reports gl (runtime.c, renderer fallback) */
    const char *used_backend=argv[2];
    {const fgo_runtime_config *rc=runtime?fgo_runtime_configuration(runtime):NULL;if(rc&&rc->backend==1&&!strcmp(argv[2],"vulkan"))used_backend="gl";}
#include "../../src/guest/boot/executor/session_report.inc"
    fgo_status write=(n<0||n>=(int)sizeof report)?FGO_IO_ERROR:fgo_runtime_write(runtime,FGO_ROOT_STATE,"whole-boot.json",report,n);
    fgo_status destroyed=owners_released?fgo_runtime_destroy(runtime):FGO_UNAVAILABLE;
    printf("whole BOOT mode=%s status=%u masks=%u/%u entries=%" PRIu64 " stop=%s; guest shutdown=%u runtime destroy=%u\n",argv[1],status,b.stats.realMilestones,b.stats.diagnosticMilestones,b.stats.functionEntries,b.stats.failureSymbol,b.destroy_status,destroyed);
    /* PORTABLE: the game ended through its own exit(0), every exit function of the image completed and the runtime was
       torn down without an error: that is a normal end of the program, exit code 0. Everything else keeps the codes the
       validation scripts know (3: stopped with everything released; 1: a fault or an incomplete teardown). */
    const int released=!write&&!stopped&&!destroyed&&!b.destroy_status&&owners_released;
    if(portable_profile&&released&&status==FGO_UNAVAILABLE&&b.stats.guestExitCalled&&b.stats.guestExitCode==0&&
       !b.teardown.exitFailed&&b.teardown.exitCompleted==b.teardown.exitRegistered&&!b.stats.abiViolations){
        printf("PORTABLE session ended normally: the game called exit(0), %" PRIu64 " of %" PRIu64 " exit functions completed, runtime released\n",b.teardown.exitCompleted,b.teardown.exitRegistered);
        return 0;}
    return released&&status==FGO_UNAVAILABLE?3:1;
}
#if defined(FGO_MAIN_EXTERNAL)
/* The platform supplies main and the guest's main thread (src/platform/ps4/ps4_main.c) and calls this on it. */
int fgo_whole_main_run(int argc,char **argv) { return run(argc,argv); }
#elif defined(_WIN32)
int main(int argc,char **argv) { return run(argc,argv); }
#else
/* The guest's main thread runs on a 256 MiB stack, as the Windows build's /STACK reservation gives it (the translated
   code's host frames are deep); the process's own main thread only starts and joins it. */
typedef struct { int argc; char **argv; int result; } main_args;
static void *main_thread(void *p) { main_args *a=p; a->result=run(a->argc,a->argv); return NULL; }
int main(int argc,char **argv) {
    main_args a={argc,argv,1};pthread_attr_t attr;pthread_t thread;
    if(pthread_attr_init(&attr)||pthread_attr_setstacksize(&attr,(size_t)256<<20)||pthread_create(&thread,&attr,main_thread,&a)){
        fprintf(stderr,"cannot start the main thread with a 256 MiB stack\n");return 1;}
    pthread_attr_destroy(&attr);pthread_join(thread,NULL);
    return a.result;
}
#endif
