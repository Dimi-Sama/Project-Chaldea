/* The C++ version of guest_binding.h; without the Rust library (src/runtime-rs/src/guest/binding.rs), and in
   tests/binding_compare. Included in whole_boot.cpp. */
#include "guest_binding.h"
#include <stddef.h>
#include <string.h>
#include <deque>
#include <mutex>
#include <string>
/* Allow-list of pass-through names: process-local, no guest code pointer, no file / device / network effect. */
static const char *const PASS_I[] = {
    /* C runtime: strings, characters, conversion, memory */
    "strcmp", "strcpy", "strcpy_s", "strcspn", "strncat", "strncmp", "strncpy", "strncpy_s", "strpbrk", "tolower", "toupper", "strcoll",
    "isalnum", "isalpha", "iscntrl", "isdigit", "islower", "isprint", "ispunct", "isspace", "isupper", "isxdigit",
    "wcslen", "wcsncmp", "wcsncpy_s", "wcsnlen", "strchr", "strrchr", "strstr", "wcsrchr", "wcsstr",
    "atoi", "strtol", "strtoul", "wcstoull", "calloc", "realloc", "_aligned_malloc", "_aligned_free", "_set_new_mode",
    "_get_heap_handle", "abs", "labs", "llabs", "rand", "srand", "_byteswap_uint64", "_byteswap_ulong", "_byteswap_ushort",
    "__stdio_common_vsprintf", "__stdio_common_vsprintf_s", "__stdio_common_vsscanf", "__stdio_common_vswprintf", "__stdio_common_vswprintf_s",
    "_errno", "strerror", "strerror_s", "_controlfp_s", "_configthreadlocale", "setlocale", "localeconv", "_set_fmode", "__p__commode",
    "_time64", "_localtime64", "_localtime64_s", "_gmtime64", "_gmtime64_s", "_mktime64", "clock", "strftime",
    "ftell", "fflush", "feof", "ferror", "fgetc", "fgets", "fputc", "fputs", "getc", "ungetc", "rewind", "setvbuf", "clearerr", "fgetpos", "fsetpos",
    "_findnext64", "_findclose", "_lock_file", "_unlock_file", "_get_stream_buffer_pointers", "fread_s", "__acrt_iob_func", "__stdio_common_vfprintf", "__stdio_common_vfscanf",
    "__std_type_info_compare", "__std_type_info_name", "__std_type_info_destroy_list", "__RTDynamicCast", "__RTtypeid",
    /* process-local system services: identity, clocks, locks on guest memory, kernel objects without a name */
    "GetCurrentProcessId", "GetCurrentThreadId", "GetCurrentThread", "GetCurrentProcess", "GetCurrentProcessorNumber",
    "GetSystemTimeAsFileTime", "GetTickCount", "QueryPerformanceCounter", "QueryPerformanceFrequency", "GetLastError",
    "IsDebuggerPresent", "IsProcessorFeaturePresent", "GetSystemInfo", "GetVersion", "InitializeSListHead",
    "InitializeSRWLock", "AcquireSRWLockExclusive", "ReleaseSRWLockExclusive", "MultiByteToWideChar", "WideCharToMultiByte",
    "lstrlenA", "lstrlenW", "MulDiv", "SwitchToThread", "Sleep", "HeapSetInformation", "HeapQueryInformation",
    "SetEvent", "ResetEvent", "WaitForSingleObject", "WaitForSingleObjectEx", "WaitForMultipleObjects",
    "SetThreadPriority", "SetThreadIdealProcessor", "MapViewOfFile", "UnmapViewOfFile", "ReleaseMutex", "LocalFree", "FormatMessageA",
    /* security descriptors for the kernel objects above: account lookup and structure builders, nothing is changed on the host */
    "GetUserNameW", "LookupAccountNameW", "InitializeSecurityDescriptor", "SetSecurityDescriptorDacl", "SetSecurityDescriptorOwner",
    "InitializeAcl", "AddAccessAllowedAce", "GetLengthSid",
    /* C++ runtime library: mutex, condition variable, thread bookkeeping, clocks (objects live in guest memory) */
    "_Mtx_init_in_situ", "_Mtx_destroy_in_situ", "_Mtx_lock", "_Mtx_unlock", "_Mtx_trylock", "_Mtx_current_owns",
    "_Cnd_init_in_situ", "_Cnd_destroy_in_situ", "_Cnd_wait", "_Cnd_signal", "_Cnd_broadcast", "_Cnd_timedwait",
    "_Thrd_id", "_Thrd_join", "_Thrd_detach", "_Thrd_yield", "_Thrd_sleep", "_Thrd_hardware_concurrency",
    "_Xtime_get_ticks", "_Query_perf_counter", "_Query_perf_frequency", "xtime_get",
};
static const char *const PASS_F1[] = {"acosf", "asinf", "atanf", "ceilf", "cosf", "expf", "exp2f", "floorf", "log10f", "log2f", "logf", "roundf", "sinf", "sqrtf", "tanf", "truncf"};
static const char *const PASS_F2[] = {"atan2f", "copysignf", "fmaxf", "fmodf", "powf", "nextafterf"};
static const char *const PASS_D1[] = {"acos", "asin", "atan", "ceil", "cos", "cosh", "exp", "fabs", "floor", "log", "log10", "sin", "sinh", "sqrt", "tan", "tanh"};
static const char *const PASS_D2[] = {"atan2", "fmod", "pow", "nextafter"};
static const char *const PASS_RD[] = {"strtod", "_difftime64"};

template <size_t N> static bool in_list(const char *const (&list)[N], const char *name) {
    for (size_t i = 0; i < N; ++i)
        if (!strcmp(list[i], name)) return true;
    return false;
}
/* The C++ library's stream and locale members (MSVCP140). On a Windows x86-64 host the library itself can
 * serve them on the guest's objects, because it defines their layout: a discovery device, recorded per symbol.
 * The portable requirement is an owned implementation of exactly the members the report lists as reached.
 * Not passed: anything that throws natively, starts threads, opens files or belongs to the concurrency runtime. */
static uint32_t binding_member(const char *name) {
    static const char *const cls[] = {"basic_ios@", "basic_ostream@", "basic_istream@", "basic_iostream@", "basic_streambuf@", "ios_base@", "locale@",
                                      "codecvt@", "codecvt_base@", "ctype@", "_Lockit@", "?setw@std@@", "?_BADOFF@std@@", "_Locinfo@", "ctype_base@", "?_Getctype@", "?_Getcvt@"};
    static const char *const never[] = {"?_X", "?_Throw", "_Thrd_start", "Concurrency", "ExceptionPtr", "?_Fiopen", "_Random_device", "?uncaught_exception", "?_Rethrow"};
    for (const char *n : never)
        if (strstr(name, n)) return FGO_BINDING_NONE;
    bool hit = false;
    for (const char *c : cls)
        if (strstr(name, c)) hit = true;
    if (!hit) return FGO_BINDING_NONE;
    size_t n = strlen(name);
    if (n > 20 && !strncmp(name, "??6?$basic_ostream@", 19) && !strcmp(name + n - 14, "QEAAAEAV01@N@Z")) return FGO_BINDING_THIS_D;
    if (n > 20 && !strncmp(name, "??6?$basic_ostream@", 19) && !strcmp(name + n - 14, "QEAAAEAV01@O@Z")) return FGO_BINDING_THIS_D;
    if (n > 20 && !strncmp(name, "??6?$basic_ostream@", 19) && !strcmp(name + n - 14, "QEAAAEAV01@M@Z")) return FGO_BINDING_THIS_F;
    return FGO_BINDING_INTEGERS;
}
static uint32_t binding_listed(const char *name) {
    if (in_list(PASS_I, name)) return FGO_BINDING_INTEGERS;
    if (in_list(PASS_F1, name)) return FGO_BINDING_F_F;
    if (in_list(PASS_F2, name)) return FGO_BINDING_F_FF;
    if (in_list(PASS_D1, name)) return FGO_BINDING_D_D;
    if (in_list(PASS_D2, name)) return FGO_BINDING_D_DD;
    if (in_list(PASS_RD, name)) return FGO_BINDING_D_INTEGERS;
    return FGO_BINDING_NONE;
}
struct fgo_modules { mutable std::mutex guard; std::deque<std::string> names; }; /* a deque: a name stays where it is */
static char binding_lower(char c){return c>='A'&&c<='Z'?(char)(c+32):c;}
extern "C" {
uint32_t fgo_binding_kind(const char *name,uint32_t cpp){
    if(!name)return FGO_BINDING_NONE;
    const uint32_t kind=binding_listed(name);return kind||!cpp?kind:binding_member(name);
}
fgo_modules *fgo_modules_create(void){return new fgo_modules;}
void fgo_modules_destroy(fgo_modules *m){delete m;}
uint64_t fgo_modules_handle(fgo_modules *m,const char *name){
    if(!m||!name)return 0;
    std::string n;for(const char *p=name;*p;++p)n+=binding_lower(*p);
    if(n.size()>4&&n.compare(n.size()-4,4,".dll"))n+=".dll";
    std::lock_guard<std::mutex> lock(m->guard);
    for(size_t i=0;i<m->names.size();++i)if(m->names[i]==n)return 0x00007E5600000000ULL+0x10000*(i+1);
    m->names.push_back(n);return 0x00007E5600000000ULL+0x10000*m->names.size();
}
const char *fgo_modules_name(const fgo_modules *m,uint64_t h){
    if(!m)return "";
    std::lock_guard<std::mutex> lock(m->guard);const uint64_t i=(h-0x00007E5600000000ULL)/0x10000;
    return i>=1&&i<=m->names.size()?m->names[i-1].c_str():"";
}
const char *fgo_binding_variable(const char *const *block,const char *name){
    const size_t n=name?strlen(name):0;if(!block||!n||strchr(name,'='))return nullptr;
    for(;*block;++block){size_t i=0;while(i<n&&(*block)[i]&&binding_lower((*block)[i])==binding_lower(name[i]))++i;if(i==n&&(*block)[n]=='=')return *block+n+1;}
    return nullptr;
}
}
