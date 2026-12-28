/* The game's socket calls on the virtual LAN: from its registers and memory to fgo_virtual_lan and back
 * (src/runtime-rs/src/guest/network.rs). */
#ifndef FGO_GUEST_LAN_H
#define FGO_GUEST_LAN_H
#include "virtual_lan.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The calls, by their number in ws2_32.dll; WSAIoctl has a name only. */
enum { FGO_GUEST_LAN_IOCTL=0,FGO_GUEST_LAN_ACCEPT=1,FGO_GUEST_LAN_BIND=2,FGO_GUEST_LAN_CLOSE=3,FGO_GUEST_LAN_CONNECT=4,
       FGO_GUEST_LAN_PEER_NAME=5,FGO_GUEST_LAN_LOCAL_NAME=6,FGO_GUEST_LAN_OPTION_GET=7,FGO_GUEST_LAN_LISTEN=13,
       FGO_GUEST_LAN_RECEIVE=16,FGO_GUEST_LAN_RECEIVE_FROM=17,FGO_GUEST_LAN_SELECT=18,FGO_GUEST_LAN_SEND=19,
       FGO_GUEST_LAN_SEND_TO=20,FGO_GUEST_LAN_OPTION_SET=21,FGO_GUEST_LAN_SHUTDOWN=22 };
/* DONE: the result is in the game's register, and *error is written if the call failed. REFUSED: the same, with an argument
 * outside what the game was seen to use; *refused names the call. STOP: nothing was done, the run cannot go on. */
enum { FGO_GUEST_LAN_DONE=0,FGO_GUEST_LAN_REFUSED=1,FGO_GUEST_LAN_STOP=2 };
/* cpu: the calling thread's cpu_t, as an import finds it (the return address is already taken off the stack). */
uint32_t fgo_guest_lan_call(uint32_t call,void *cpu,fgo_virtual_lan *,int32_t *error,const char **refused);
#ifdef __cplusplus
}
#endif
#endif
