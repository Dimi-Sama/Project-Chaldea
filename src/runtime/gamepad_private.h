#ifndef FGO_GAMEPAD_PRIVATE_H
#define FGO_GAMEPAD_PRIVATE_H
#include "gamepad.h"
/* A device backend that lives in its own translation unit (gamepad_sdl3.c). poll fills *out for the device in
   use (connected = 0: none) and keeps the identity fields of *info current (device, type, vendor, product, slot,
   devices, switches); the counters and the connected flag belong to gamepad.c. destroy releases impl. */
typedef struct {
    void (*poll)(void *impl,uint64_t now_ns,fgo_gamepad_info *info,fgo_gamepad_state *out);
    void (*destroy)(void *impl);
} fgo_gamepad_impl_ops;
fgo_status fgo_gamepad_create_impl(const char *backend,const fgo_gamepad_impl_ops *ops,void *impl,fgo_gamepad **out);
#endif
