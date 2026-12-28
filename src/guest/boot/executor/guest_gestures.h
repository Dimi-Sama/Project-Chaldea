#ifndef FGO_GUEST_GESTURES_H
#define FGO_GUEST_GESTURES_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* What touches the screen in the player's place: the title when the PC's menu has chosen a Master, the "continue" button of a
   returning one, and the scripts of the tests (FGO_PORTABLE_OWNED_*). Every touch goes the way of the mouse; the game's state
   is only read. One thread: the game's main thread. */
enum { FGO_GESTURES_CLICK=1,FGO_GESTURES_TERMS=2,FGO_GESTURES_RETURNING=4,FGO_GESTURES_BATTLE=8 };   /* the tests that are on */
typedef struct {
    void (*log)(const char *text);
    uint32_t (*passes)(void);                                          /* of the game, until now */
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);             /* of any address. 0: it cannot be read */
    void (*touch)(uint32_t kind,uint32_t x,uint32_t y);                /* FGO_POINTER_*, 0..65535 */
    void (*captures)(uint32_t stride,uint32_t burst,uint32_t replace); /* private captures of the next images; unless some are due and REPLACE is 0 */
    uint64_t (*presents)(void);                                        /* images shown until now */
    uint32_t (*captured)(void);                                        /* the last image shown was a captured one */
    uint32_t (*mode)(uint32_t *main_sub_phase);                        /* the game's mode, and the sub mode's phase. 0: unknown */
    const uint64_t *card_entry;                                        /* the task of the registration, once it was seen */
    uint32_t tests;                                                    /* FGO_GESTURES_* */
} fgo_gestures_host;
typedef struct {
    uint32_t title_ready;                                              /* the attract mode and its data are there */
    uint32_t returning;                                                /* a returning Master's "continue" is to be pressed */
    uint32_t start;                                                    /* the PC's menu waits for the game to leave its title */
} fgo_gestures_now;
typedef struct {
    uint32_t clicked,terms_start,terms_events,terms_done;              /* the tests' progress */
    uint64_t selector;                                                 /* the entry selector of this session; 0 none */
} fgo_gestures_facts;
typedef struct fgo_gestures fgo_gestures;
fgo_gestures *fgo_gestures_create(const fgo_gestures_host *);
void fgo_gestures_destroy(fgo_gestures *);
void fgo_gestures_reset(fgo_gestures *);                               /* another Master's session begins */
void fgo_gestures_end(fgo_gestures *);                                 /* the session is over */
void fgo_gestures_mode(fgo_gestures *,uint32_t main,uint32_t sub);     /* the game entered a mode; 100 and a scene: its menu */
/* One of these functions is entered: 88e3f0 (when `returning`), 3bb790, 879c10, 88d660, 883160, dd0900 */
void fgo_gestures_enter(fgo_gestures *,void *cpu,uint32_t rva);
void fgo_gestures_pass(fgo_gestures *,const fgo_gestures_now *);       /* before the pointer is read */
void fgo_gestures_script(fgo_gestures *);                              /* after it: FGO_PORTABLE_OWNED_TAPS */
void fgo_gestures_get(const fgo_gestures *,fgo_gestures_facts *);
uint32_t fgo_gestures_receipt(const fgo_gestures *,char *out,uint32_t room);  /* of the test "returning". Its length */
#ifdef __cplusplus
}
#endif
#endif
