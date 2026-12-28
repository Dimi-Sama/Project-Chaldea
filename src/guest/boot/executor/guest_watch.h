/* What the log tells about the game's own screens and start (src/runtime-rs/src/guest/watch.rs): which mode it is in, the
 * errors it raises, its start-up checks, its card, deck, shop, sortie and menu screens, the sounds it asks for, its shutdown.
 * It only looks: nothing of the game is changed. */
#ifndef FGO_GUEST_WATCH_H
#define FGO_GUEST_WATCH_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_WHOLE_BOOT_MODE_TRANSITIONS=16 };
/* What it found so far. They are fields of fgo_whole_boot_stats too (whole_boot.h), and part of what the runner decides by.
   - startup: TaskSystemStartup, nine checks; 0x10 and 0x14 stay raw until the consumers of each class give them a meaning.
   - mode: the mode manager at the image's own transition function 0x27ea60 and at the initialisers of the mode records, never
     inferred from an exit callback. The numbers are the image's own (main 0 STARTUP, 1 ADVERTISE, 5 APP_ERROR; sub
     1 SYSTEM_STARTUP, 3 WARNING, 4 ADV_LOGO, 49 APP_ERROR).
   - startupExit: what the image's own state was when the exit callback of SYSTEM_STARTUP ran.
   - lfs: the LAN file task (lfs::TaskLfs, update 0x822220) and its client object. state +0x84, result +0x80, server flag
     +0x88; client state / result: the image's client state machine 0x8202e0 (+0 / +4).
   - creditSource, creditExit: the ordinary credit configuration, as the image reads it. */
#define FGO_WATCH_FACTS \
    uint32_t startupObserved,startupTaskState,startupCheckArmed[9],startupCheckState[9],startupCheckResult[9]; \
    uint32_t startupCountdown,startupArmedAtPass,startupCheckSecondState[9]; \
    uint32_t dataTaskObserved,dataTaskState,dataTaskFlags18,dataTaskFlags1c; \
    uint32_t dataPendingObserved,dataPendingHandle,dataPendingFlags; \
    uint32_t modeTransitionCount; \
    struct { uint32_t fromMain,fromSub,toMain,toSub,pass; } modeTransitions[FGO_WHOLE_BOOT_MODE_TRANSITIONS]; \
    uint32_t modeObserved,modeMain,modeSub,modeMainPhase,modeSubPhase; \
    uint32_t appErrorRequests,appErrorFirstNumber,appErrorFirstPass; \
    uint32_t gameErrorsRaised,gameErrorFirstNumber,gameErrorFirstSubNumber,gameErrorFirstPass,gameErrorFirstSite; \
    uint32_t startupExitObserved,startupExitCompletionFlag,startupExitMainChangeRequested,startupExitRequestedMain,startupExitPass; \
    uint32_t lfsObserved,lfsState,lfsResult,lfsServer,lfsUpdates,lfsFinishedPass,lfsClientState,lfsClientResult,lfsClientConnected; \
    uint32_t creditSourceReadObserved,creditSourceFreePlay,creditSourceCoinToCredit,creditSourceCaller; \
    uint32_t creditExitReadObserved,creditExitFreePlay,creditExitCoinToCredit; \
    uint32_t error920Raised,error949Raised; \
    uint32_t portableMilestones,portableDataEntered,portableAdvCmnRequested,portableAdvCmnReady; \
    uint32_t portableAdvertiseInit,portableAdvLogoInit,portableTitleRequest,portableSelector; \
    uint32_t portableDeckResolutions,portableDeckServants,portableDeckEquips; int32_t portableDeckLastResult;
typedef struct { FGO_WATCH_FACTS } fgo_watch_facts;
typedef struct {
    void (*log)(const char *text);
    uint32_t (*entered)(uint32_t rva);                               /* how often a function of the image was, until now */
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);           /* at most 16 bytes, of any address. 0: it cannot be read */
    /* a function of the game (its address in the image), up to four arguments; the registers are afterwards what they were */
    uint64_t (*call)(void *cpu,uint64_t rva,const uint64_t *args,uint32_t count);
    uint32_t (*frames)(void *cpu,uint32_t *rva,uint32_t room);       /* the functions under way, the innermost first */
    void (*scene)(uint32_t main,uint32_t sub);                       /* another mode, or (100, scene of the menu's task) */
    void (*resources)(void);                                         /* log what the renderer holds, at a change of mode */
    fgo_watch_facts *facts;
    uint32_t portable,arcade;                                        /* the PC profile; the cabinet's services are there */
} fgo_watch_host;
typedef struct fgo_watch fgo_watch;
fgo_watch *fgo_watch_create(const fgo_watch_host *); /* the facts stay until the end */
void fgo_watch_destroy(fgo_watch *);
/* The function at `rva` is entered (cpu: the thread's cpu_t, the return address on its stack). MAIN: by the game's main
   thread. 1: the game's own shutdown begins with it. */
uint32_t fgo_watch_enter(fgo_watch *,void *cpu,uint32_t rva,uint32_t main);
#ifdef __cplusplus
}
#endif
#endif
