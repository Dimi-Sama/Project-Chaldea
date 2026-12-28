#include "game_module.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

static const fgo_game_module *module;

#ifdef _WIN32
static std::wstring module_path() {
    std::wstring path(32768, L'\0');
    DWORD n = GetEnvironmentVariableW(L"FGO_GAME_CODE", &path[0], (DWORD)path.size());
    if (n && n < path.size()) { path.resize(n); return path; }
    n = GetModuleFileNameW(nullptr, &path[0], (DWORD)path.size());
    path.resize(n);
    const size_t slash = path.find_last_of(L"\\/");
    return path.substr(0, slash == std::wstring::npos ? 0 : slash + 1) + L"fgo-game.dll";
}
static void *symbol(std::string &error) {
    HMODULE library = LoadLibraryExW(module_path().c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!library) { error = "cannot be loaded (error " + std::to_string(GetLastError()) + ")"; return nullptr; }
    void *f = (void *)GetProcAddress(library, FGO_GAME_MODULE_OPEN);
    if (!f) error = "is not a translated game";
    return f;
}
#else
static std::string module_path() {
    const char *given = getenv("FGO_GAME_CODE");
    if (given && *given) return given;
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof self);
    std::string path(self, n > 0 ? (size_t)n : 0);
    return path.substr(0, path.rfind('/') + 1) + "libfgo-game.so";
}
static void *symbol(std::string &error) {
    void *library = dlopen(module_path().c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library) { error = std::string("cannot be loaded: ") + dlerror(); return nullptr; }
    void *f = dlsym(library, FGO_GAME_MODULE_OPEN);
    if (!f) error = "is not a translated game";
    return f;
}
#endif

extern "C" const fgo_game_module *fgo_game_module_load(const fgo_game_host *host) {
    if (module) return module;
    std::string error;
    if (void *f = symbol(error)) {
        const fgo_game_module *m = ((fgo_game_module_open_fn)f)(host);
        if (m && m->abi == FGO_GAME_MODULE_ABI && m->bytes == sizeof *m && m->function_count) return module = m;
        error = "was made for another version of the program: prepare the game again";
    }
    fprintf(stderr, "portable.game_module the translated game %s\n", error.c_str());
    return nullptr;
}
extern "C" const fgo_game_module *fgo_game_module_loaded(void) { return module; }
