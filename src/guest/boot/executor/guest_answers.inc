/* The C++ version of guest_answers.h; without the Rust library (src/runtime-rs/src/guest/answers.rs), and in
   tests/answers_compare. Included in whole_boot.cpp, which has the registers (R32, R64, R128) and their names. */
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#define ANSWER_M8(a) (*(uint8_t *)(uintptr_t)(a))
#define ANSWER_M16(a) (*(uint16_t *)(uintptr_t)(a))
#define ANSWER_M32(a) (*(uint32_t *)(uintptr_t)(a))
#define ANSWER_M64(a) (*(u64 *)(uintptr_t)(a))
struct fgo_answers {
    fgo_answers_host host;
    std::atomic<bool> quit_requested{false};
    bool quit_posted=false;
    unsigned said[6]={},said_com_end=0;std::atomic<unsigned> said_offline{0},said_name{0};
    explicit fgo_answers(const fgo_answers_host &h):host(h){}
    void log(const char *format,...){char text[4096];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
};
/* one call: the names of the runner's own state are kept short here */
struct Answering {
    fgo_answers &a;const fgo_answers_host &h;cpu_t *s;u64 ret;const char *name;
    typedef unsigned long long Long;
    Long rva()const{return ret>=h.image&&ret-h.image<h.image_bytes?ret-h.image:ret;}
    static u64 bits(double v){u64 b;memcpy(&b,&v,8);return b;}
    static u32 bits(float v){u32 b;memcpy(&b,&v,4);return b;}
    static double real(u64 v){double d;memcpy(&d,&v,8);return d;}
    static float real(u32 v){float d;memcpy(&d,&v,4);return d;}
    static u64 fp_class(bool nan,bool inf,bool zero,bool denorm){return (u16)(int16_t)(nan?2:inf?1:zero?0:denorm?-2:-1);} /* _NANCODE 2, _INFCODE 1, 0, _DENORM -2, _FINITE -1 */
    static bool served(fgo_status status,bool native_failure){
        if(status==FGO_OK)return true;
        if(status==FGO_DRIVER_ERROR)return native_failure;
#ifndef _WIN32
        /* The provider supplies a real failure answer when this host has no native service. Let the original caller
           handle that failure; never manufacture an acquisition or accept an untouched success output. */
        if(status==FGO_UNAVAILABLE&&native_failure)return true;
#endif
        return false;
    }
    void failure(fgo_status status,const char *operation,uint32_t native,unsigned &lines){
#ifndef _WIN32
        if(status==FGO_UNAVAILABLE&&lines<4){++lines;a.log("SERVICE C12: %s unavailable on Linux; native failure 0x%08x returned to original caller; no native service acquired",operation,native);}
#else
        (void)status;(void)operation;(void)native;(void)lines;
#endif
    }
    uint32_t sockets(){
        fgo_boot_wsa_result result={};fgo_status st=fgo_boot_startup_wsa_startup(h.startup,(u16)R32(RCX),&result);
        if(!served(st,result.native_result!=0))return FGO_ANSWER_UNAVAILABLE;
        failure(st,"WSAStartup",(uint32_t)result.native_result,a.said[0]);
        if(R64(RDX)){
            struct {uint16_t wVersion,wHighVersion,iMaxSockets,iMaxUdpDg;const void *lpVendorInfo;char szDescription[257],szSystemStatus[129],zero[6];} data={}; /* WSADATA */
            data.wVersion=result.version;data.wHighVersion=result.highest_version;data.iMaxSockets=result.max_sockets;data.iMaxUdpDg=result.max_udp_datagram;
            data.lpVendorInfo=result.borrowed_vendor_information;memcpy(data.szDescription,result.description,sizeof data.szDescription);
            memcpy(data.szSystemStatus,result.system_status,sizeof data.szSystemStatus);memcpy((void*)R64(RDX),&data,sizeof data);
        }
        R64(RAX)=(u32)result.native_result;return FGO_ANSWER_DONE;
    }
    uint32_t socket(){
        u32 owner=h.function_at(ret);const bool known=owner==0x104a40||owner==0x119d90||owner==0x119e90;
        if(h.lan){
            /* Only the image's three socket constructors: UDP 0x104a40, TCP listener 0x119d90, TCP client 0x119e90. */
            if(!h.arcade||!known)return FGO_ANSWER_UNAVAILABLE;
            int32_t error=0;u64 value=fgo_vlan_socket(h.lan,h.lan_node,(int32_t)R32(RCX),(int32_t)R32(RDX),(int32_t)R32(R8_),&error);
            if(value==FGO_VLAN_INVALID_SOCKET)*h.socket_error()=error;
            R64(RAX)=value;return FGO_ANSWER_DONE;
        }
        /* Real local configuration is immutable for the worker lifetime. No syscall, endpoint, packet, multicast discovery or
           authentication is attempted. Each of the three constructors stores WSAGetLastError and reports failure to its caller.
           Fourth caller, reached after the first-summon presentation: 0x10f5d80, the ping socket of the versus network library
           (task NtvsMain 0xdec00 -> 0xe4670 -> 0xebd40 -> 0x10e8920 -> socket(2, 2, 0)). A failed socket is recorded through
           0x10eae20 with WSAGetLastError and reported as -1; 0xebd40 then leaves its "ping ready" flag clear and tries again on
           its own timer. */
        uint64_t value=0;int32_t error=0;int stream=(int32_t)R32(RDX)==1;
        if(!h.arcade||(!known&&owner!=0x10f5d80)||
           (stream?fgo_network_state_offline_stream(h.network,(int32_t)R32(RCX),(int32_t)R32(RDX),(int32_t)R32(R8_),&value,&error)
                  :fgo_network_state_offline_datagram(h.network,(int32_t)R32(RCX),(int32_t)R32(RDX),(int32_t)R32(R8_),&value,&error)))return FGO_ANSWER_UNAVAILABLE;
        *h.socket_error()=error;R64(RAX)=value;
        if(a.said_offline++<24)a.log("NETWORK socket IPv4 %s unavailable in OFFLINE provider, error=%d ret=%llx; no endpoint created",stream?"TCP":"UDP",error,rva());
        return FGO_ANSWER_DONE;
    }
    /* dotted decimal -> address in network byte order, INADDR_NONE when malformed */
    static u32 address(const char *p){
        u32 part[4]={},n=0;bool ok=p&&*p;
        while(ok&&n<4){
            if(*p<'0'||*p>'9'){ok=false;break;}
            u32 v=0;while(*p>='0'&&*p<='9'){v=v*10+(u32)(*p++-'0');if(v>255)ok=false;}
            part[n++]=v;if(*p=='.')++p;else break;
        }
        if(ok&&(n!=4||*p))ok=false;
        return ok?(part[0]|part[1]<<8|part[2]<<16|part[3]<<24):0xFFFFFFFFu;
    }
    /* DWORD GetModuleFileNameA(HMODULE module, char *buffer, DWORD size), for the program itself (module 0) only: the guest
       program is argv[0] ("ago.exe") in the application directory the file provider already reports as the current directory
       (LEGACY: the game directory). No host path is disclosed. Truncation follows the API: size characters stored including
       the terminator, size returned, ERROR_INSUFFICIENT_BUFFER. Any other module handle is an explicit stop. */
    uint32_t module_name(){
        const u64 out=R64(RDX);const u32 size=R32(R8_);std::string path;
        if(R64(RCX))return FGO_ANSWER_OTHER_MODULE;
        if(!h.legacy){char dir[16384];uint64_t n=0;h.lock_files(1);const int r=fgo_boot_files_app_directory(h.files,dir,sizeof dir,&n);h.lock_files(0);
            if(r||!n)return FGO_ANSWER_UNAVAILABLE;
            path.assign(dir,(size_t)n-1);}
        if(!path.empty()&&path.back()!='\\'&&path.back()!='/')path+='\\';
        path+="ago.exe";
        if(a.said_name++<4)a.log("STARTUP program module path requested (from %llx): application directory + argv[0], %zu characters",(Long)(ret-h.image),path.size());
        if(!out||!size){h.last_error(122);R64(RAX)=0;return FGO_ANSWER_DONE;}
        const u32 n=path.size()<size?(u32)path.size():size-1;
        memcpy((void*)out,path.data(),n);ANSWER_M8(out+n)=0;
        if(path.size()>=size){h.last_error(122);R64(RAX)=size;return FGO_ANSWER_DONE;}
        R64(RAX)=n;return FGO_ANSWER_DONE;
    }
    uint32_t metric(){
        fgo_surface_info info={};if(h.surface(0,&info))return FGO_ANSWER_UNAVAILABLE;
        /* The guest owns its original fixed-size drawable; the host may letterbox that drawable into a differently sized
           physical presentation window. */
        if(R32(RCX)==0)R64(RAX)=info.render_width;else if(R32(RCX)==1)R64(RAX)=info.render_height;
        else if(R32(RCX)==94/*SM_DIGITIZER*/){
            uint32_t there=0;if(h.window_callbacks(&there)||there)return FGO_ANSWER_UNAVAILABLE;
            R64(RAX)=0;a.log("C20 no legacy digitizer/callback provider; SM_DIGITIZER capabilities0");
        }else return FGO_ANSWER_UNAVAILABLE;
        return FGO_ANSWER_DONE;
    }
    /* BOOL PeekMessageA(MSG *, ...): once per pass of the image's main loop. The owned surface is pumped here. The image never
       receives window messages (its window procedure is not registered with the owned surface) except the one it must act on:
       when the surface is closed, or the session's pass budget is used up (FGO_BOOT_FRAMES), it is handed WM_QUIT and leaves
       its loop by itself. */
    uint32_t peek(){
        u64 message=R64(RCX);bool quit=false;
        fgo_surface_info info={};if(!h.surface(1,&info)&&info.close_requested)quit=true;
        if(h.most_peeks&&*h.peeks>=h.most_peeks)quit=true;
        const bool menu_quit=a.quit_requested;
        if(menu_quit)quit=true;
        const bool time_limit=*h.quit_at&&h.now()>*h.quit_at;
        if(time_limit)quit=true;
        bool startup_budget=h.most_start_passes&&*h.armed_at&&*h.start_state==3&&h.start_passes()>=*h.armed_at+h.most_start_passes;
        if(startup_budget)quit=true;
        if(!(*h.peeks)++)a.log("MAIN LOOP entered: first PeekMessageA from %llx",rva());
        if(quit&&message&&!a.quit_posted){
            a.quit_posted=true;
            for(unsigned i=0;i<48;i+=8)ANSWER_M64(message+i)=0;ANSWER_M32(message+8)=0x12;
            a.log("MAIN LOOP: WM_QUIT handed to the image after %llu passes (%s)",(Long)*h.peeks,startup_budget?"startup observation budget":h.most_peeks&&*h.peeks>h.most_peeks?"session pass budget":time_limit?"session time limit":menu_quit?"Exit / Quit chosen in the game's menu":"surface closed");
            R64(RAX)=1;return FGO_ANSWER_DONE;
        }
        R64(RAX)=0;return FGO_ANSWER_DONE;
    }
    /* BOOL ShowWindow(HWND, int): the owned surface is created visible and stays so; the answer is the previous visibility the
       contract asks for. */
    uint32_t show(){
        a.log("C11 ShowWindow(command %u) from %llx: owned surface already visible",R32(RDX),rva());R64(RAX)=1;
        /* read only: the renderer's own render-size settings, after its initialisation (0xc0e010, called by 0x27b400 before this
           ShowWindow): preset 0x1c15368 (1 = 1280x720, 2 = 1920x1080, else the configuration's size), quality flags 0x1c15364 /
           0x1c15365 (quality 0 halves the size), multiplier 0x1c152d8 (1/2/3 = x2/x4/x8), and the resulting internal size
           0x1cb0a48 / 0x1cb0a4c */
        const u64 i=h.image;u32 taa_flag=ANSWER_M32(i+0x1c152cc);
        a.log("portable.render_size mode_index=%u mode=%ux%u preset=%u quality_flags=%u/%u multiplier=%u flags234=%u/%u internal=%ux%u taa_flag_1c152cc=%u",
              ANSWER_M32(i+0x1c152c4),ANSWER_M32(i+0x1c15a98),ANSWER_M32(i+0x1c15a9c),ANSWER_M32(i+0x1c15368),(u32)ANSWER_M8(i+0x1c15364),(u32)ANSWER_M8(i+0x1c15365),
              ANSWER_M32(i+0x1c152d8),(u32)ANSWER_M8(i+0x1c152d4),(u32)ANSWER_M8(i+0x1c152d5),ANSWER_M32(i+0x1cb0a48),ANSWER_M32(i+0x1cb0a4c),taa_flag);
        const char *taa_env=getenv("FGO_TAA");if(!taa_env)taa_env=getenv("FGO_AA");
        if(taa_env&&(!strcmp(taa_env,"1")||!strcmp(taa_env,"native")||!strcmp(taa_env,"on")||!strcmp(taa_env,"true"))){
            if(!taa_flag){ANSWER_M32(i+0x1c152cc)=1;a.log("portable.taa: confirmed override 0x1c152cc = 1");}
            else a.log("portable.taa: verified engine flag 0x1c152cc = 1 from -aa argument");
        }
        return FGO_ANSWER_DONE;
    }
    uint32_t answer(uint32_t call){
        const u64 first=R64(RCX);fgo_status st;int32_t r=0;uint32_t u=0;uint64_t old=0;
        switch(call){
        case FGO_ANSWER_FLOAT_SIGN:R64(RAX)=(R32(XMM0_)>>16)&0x8000u;break;           /* int _fdsign(float) */
        case FGO_ANSWER_DOUBLE_SIGN:R64(RAX)=(u32)(R64(XMM0_)>>48)&0x8000u;break;     /* int _dsign(double) */
        case FGO_ANSWER_FLOAT_TEST:{u32 v=ANSWER_M32(first),e=(v>>23)&0xFF,m=v&0x7FFFFF;R64(RAX)=fp_class(e==0xFF&&m,e==0xFF&&!m,!e&&!m,!e&&m);break;}   /* short _fdtest(float *) */
        case FGO_ANSWER_DOUBLE_TEST:{u64 v=ANSWER_M64(first),e=(v>>52)&0x7FF,m=v&0xFFFFFFFFFFFFFULL;R64(RAX)=fp_class(e==0x7FF&&m,e==0x7FF&&!m,!e&&!m,!e&&m);break;}
        case FGO_ANSWER_COMPARE:{double x=real((u64)R64(XMM0_)),y=real((u64)R64(XMM0_+0x40));R64(RAX)=x<y?1:x==y?2:x>y?4:0;break;} /* int _dpcomp(double, double): _FP_LT 1, _FP_EQ 2, _FP_GT 4 */
        case FGO_ANSWER_FREXP:{int e=0;double v=frexp(real((u64)R64(XMM0_)),&e);ANSWER_M32(R64(RDX))=(u32)e;R128(XMM0_)=(u128)bits(v);break;}
        case FGO_ANSWER_MODF:{double ip=0,v=modf(real((u64)R64(XMM0_)),&ip);ANSWER_M64(R64(RDX))=bits(ip);R128(XMM0_)=(u128)bits(v);break;}
        case FGO_ANSWER_MODFF:{float ip=0,v=modff(real((u32)R32(XMM0_)),&ip);ANSWER_M32(R64(RDX))=bits(ip);R128(XMM0_)=(u128)bits(v);break;}
        case FGO_ANSWER_LDIV:{int32_t n=(int32_t)R32(RCX),d=(int32_t)R32(RDX);if(d==0||(n==INT32_MIN&&d==-1))return FGO_ANSWER_DIVISION; /* ldiv_t is 8 bytes and comes back in RAX */
            R64(RAX)=(u64)(u32)(n/d)|((u64)(u32)(n%d)<<32);break;}
        case FGO_ANSWER_SWAP16:{u16 v=(u16)R32(RCX);R64(RAX)=(u16)((v<<8)|(v>>8));break;}
        case FGO_ANSWER_SWAP32:R64(RAX)=__builtin_bswap32(R32(RCX));break;
        case FGO_ANSWER_ADDRESS:R64(RAX)=address((const char*)first);break;
        case FGO_ANSWER_APP_TYPE:if(fgo_boot_startup_set_app_type(h.startup,R32(RCX)))return FGO_ANSWER_UNAVAILABLE;break;
        case FGO_ANSWER_ARGV:r=-1;st=fgo_boot_startup_configure_argv(h.startup,R32(RCX),&r);if(st==FGO_UNAVAILABLE)return FGO_ANSWER_UNAVAILABLE;R64(RAX)=(u32)r;break;
        case FGO_ANSWER_ENVIRONMENT:r=-1;if(fgo_boot_startup_initialize_environment(h.startup,&r))return FGO_ANSWER_UNAVAILABLE;R64(RAX)=(u32)r;break;
        case FGO_ANSWER_MATH_HANDLER:if(fgo_boot_startup_set_guest_math_handler(h.startup,first))return FGO_ANSWER_UNAVAILABLE;break;
        case FGO_ANSWER_INVALID_HANDLER:if(fgo_boot_startup_set_guest_invalid_handler(h.startup,first,&old))return FGO_ANSWER_UNAVAILABLE;R64(RAX)=old;break;
        case FGO_ANSWER_FILTER:if(fgo_boot_startup_set_guest_unhandled_filter(h.startup,first,&old))return FGO_ANSWER_UNAVAILABLE;R64(RAX)=old;break;
        case FGO_ANSWER_SOCKETS:return sockets();
        case FGO_ANSWER_SOCKETS_END:st=fgo_boot_startup_wsa_cleanup(h.startup,&r);if(!served(st,r!=0))return FGO_ANSWER_UNAVAILABLE;failure(st,"WSACleanup",(uint32_t)r,a.said[1]);R64(RAX)=(u32)r;break;
        case FGO_ANSWER_SOCKET_ERROR:
            if(*h.socket_error()){R64(RAX)=(u32)*h.socket_error();break;}
            st=fgo_boot_startup_wsa_last_error(h.startup,&r);
            if(st!=FGO_OK
#ifndef _WIN32
               &&!(st==FGO_UNAVAILABLE&&r!=0)
#endif
            )return FGO_ANSWER_UNAVAILABLE;
            failure(st,"WSAGetLastError",(uint32_t)r,a.said[2]);R64(RAX)=(u32)r;break;
        case FGO_ANSWER_SOCKET:return socket();
        case FGO_ANSWER_COM:if(first)return FGO_ANSWER_UNAVAILABLE;st=fgo_boot_startup_co_initialize(h.startup,R32(RDX),&r);if(!served(st,r<0))return FGO_ANSWER_UNAVAILABLE;
            failure(st,"CoInitializeEx",(uint32_t)r,a.said[3]);R64(RAX)=(u32)r;break;
        /* CoUninitialize returns nothing. With no outstanding CoInitializeEx of the guest (the image's exit path 0x27a320 calls it once
           more than its successful initialisations) there is nothing of the guest's to release, and the host's own COM state must not be
           released on its behalf: the call is answered as the empty call it then is. */
        case FGO_ANSWER_COM_END:st=fgo_boot_startup_co_uninitialize(h.startup);
            if(st==FGO_UNAVAILABLE){if(a.said_com_end<4){++a.said_com_end;a.log("SERVICE COM: CoUninitialize with no outstanding guest initialisation: nothing released (from %llx)",rva());}}
            else if(st!=FGO_OK)return FGO_ANSWER_UNAVAILABLE;
            break;
        case FGO_ANSWER_TIMER:st=fgo_boot_startup_time_begin(h.startup,R32(RCX),&u);if(!served(st,u!=0))return FGO_ANSWER_UNAVAILABLE;failure(st,"timeBeginPeriod",u,a.said[4]);R64(RAX)=u;break;
        case FGO_ANSWER_TIMER_END:st=fgo_boot_startup_time_end(h.startup,R32(RCX),&u);if(!served(st,u!=0))return FGO_ANSWER_UNAVAILABLE;failure(st,"timeEndPeriod",u,a.said[5]);R64(RAX)=u;break;
        case FGO_ANSWER_MODULE_NAME:return module_name();
        case FGO_ANSWER_NO_INPUT:
            /* No legacy DirectInput COM provider is installed in this portable runtime.
               This is a real unavailable capability, never an interface/success token. */
            if(R64(R9_))ANSWER_M64(R64(R9_))=0;R64(RAX)=0x80004002u;a.log("C20 DirectInput interface unavailable; output null, HRESULT E_NOINTERFACE");break;
        case FGO_ANSWER_NO_MEDIA:R64(RAX)=0x80004001u;a.log("C20 movie-decoder provider unavailable; MFStartup E_NOTIMPL");break;
        case FGO_ANSWER_NO_CLASS:{const u64 out=ANSWER_M64(R64(RSP)+0x20);if(out)ANSWER_M64(out)=0;
            a.log("C19 COM class provider unavailable: CoCreateInstance({%08x-%04x-...}) answered REGDB_E_CLASSNOTREG (from %llx)",first?ANSWER_M32(first):0,first?ANSWER_M16(first+4):0,rva());
            R64(RAX)=0x80040154u;break;}
        case FGO_ANSWER_METRIC:return metric();
        /* Symbol handler of the debugging library: the daemon client library asks for it once, to attach stack traces
           to its own exception objects. No symbol handler exists in this runtime: initialisation reports failure
           and the library records that it has none. */
        case FGO_ANSWER_SYMBOL_OPTIONS:R64(RAX)=R32(RCX);break;
        case FGO_ANSWER_NO_SYMBOLS:a.log("SERVICE symbols: %s answered FALSE from %llx: no symbol handler in this runtime",name?name:"",rva());h.last_error(50);R64(RAX)=0;break;
        case FGO_ANSWER_PEEK:return peek();
        case FGO_ANSWER_SHOW:return show();
        /* TranslateMessage / DispatchMessageA: only reached for the WM_QUIT record handed over by peek. No character message is
           produced and no window procedure receives it, as for a thread message without a window. */
        case FGO_ANSWER_MESSAGE:if(!a.quit_posted||!first||ANSWER_M32(first+8)!=0x12)return FGO_ANSWER_OTHER_MESSAGE;R64(RAX)=0;break;
        default:return FGO_ANSWER_UNAVAILABLE;
        }
        return FGO_ANSWER_DONE;
    }
};
extern "C" {
fgo_answers *fgo_answers_create(const fgo_answers_host *h){return h?new fgo_answers(*h):nullptr;}
void fgo_answers_destroy(fgo_answers *a){delete a;}
void fgo_answers_quit(fgo_answers *a){if(a)a->quit_requested=true;}
uint32_t fgo_answers_call(fgo_answers *a,uint32_t call,void *cpu,uint64_t ret,const char *name){
    if(!a)return FGO_ANSWER_UNAVAILABLE;
    Answering one{*a,a->host,(cpu_t*)cpu,ret,name};return one.answer(call);
}
/* The image's memcpy/memmove/memset imports: the host library's own routines on the guest bytes, which is what the
   import is on the original platform (ordinary stores). Both copy imports are served overlap-safe. */
uint32_t fgo_answers_copy(void *cpu){
    cpu_t *s=(cpu_t*)cpu;const u64 to=R64(RCX),from=R64(RDX),bytes=R64(R8_);
    if(bytes&&(!to||!from||to>UINT64_MAX-bytes||from>UINT64_MAX-bytes))return 0;
    if(bytes)memmove((void*)to,(const void*)from,(size_t)bytes);
    R64(RAX)=to;return 1;
}
uint32_t fgo_answers_fill(void *cpu){
    cpu_t *s=(cpu_t*)cpu;const u64 to=R64(RCX),bytes=R64(R8_);
    if(bytes&&(!to||to>UINT64_MAX-bytes))return 0;
    if(bytes)memset((void*)to,(int)(uint8_t)R32(RDX),(size_t)bytes);
    R64(RAX)=to;return 1;
}
}
