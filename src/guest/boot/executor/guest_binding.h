#ifndef FGO_GUEST_BINDING_H
#define FGO_GUEST_BINDING_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Which functions of the system the game's calls may reach as they are, and by which way their arguments go; the handles of
   the modules that the game asks for; the variables of the game's own environment. In Rust:
   src/runtime-rs/src/guest/binding.rs; without the Rust library: guest_binding.inc. */
enum { FGO_BINDING_NONE,            /* not allowed: an adapter is needed */
       FGO_BINDING_INTEGERS,        /* up to twelve integers or pointers */
       FGO_BINDING_F_F,FGO_BINDING_F_FF,FGO_BINDING_D_D,FGO_BINDING_D_DD,
       FGO_BINDING_D_INTEGERS,      /* a double, from integers */
       FGO_BINDING_THIS_D,FGO_BINDING_THIS_F }; /* an object and a double, or a float */
/* cpp: the name is one of the C++ library's (MSVCP140), whose stream and locale members are allowed too */
uint32_t fgo_binding_kind(const char *name,uint32_t cpp);
/* Handles are made up, one for each name (without case, ".dll" may be left out), in the order of the first request. Any thread. */
typedef struct fgo_modules fgo_modules;
fgo_modules *fgo_modules_create(void);
void fgo_modules_destroy(fgo_modules *);
uint64_t fgo_modules_handle(fgo_modules *,const char *name);
/* "": no such handle. It lives as long as the modules do */
const char *fgo_modules_name(const fgo_modules *,uint64_t handle);
/* getenv in a block of "name=value", which ends with a null; the name without case. Null: not there */
const char *fgo_binding_variable(const char *const *block,const char *name);
#ifdef __cplusplus
}
#endif
#endif
