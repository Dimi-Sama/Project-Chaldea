#ifndef FGO_GUEST_PLAYER_H
#define FGO_GUEST_PLAYER_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Test only (FGO_PORTABLE_OWNED_BATTLE=1): an unattended player, for the first lessons of the battle tutorial and for a real
   Grand Order battle. From what a player sees it decides which keys, buttons and places to press; it never writes to the
   game, and whether a lesson is cleared or a battle is won is the game's own business. */
typedef struct {
    uint32_t pass;                                    /* the game's own pass */
    uint32_t phase,step;                              /* of the tutorial, when one runs (3: the lesson is on); ~0 otherwise */
    float distance;                                   /* to the tutorial's target */
    uint32_t dash,left;                               /* the lesson's count of passes in a dash; repetitions still asked for */
    uint32_t cleared,timed_out;                       /* lessons, until now */
    int32_t lever_x,lever_y;                          /* what the game holds as the player's lever */
    uint64_t presents;                                /* images shown until now */
    uint32_t battle;                                  /* a real battle's mode, not the tutorial's */
} fgo_player_pass;
typedef struct {
    void (*log)(const char *text);
    void (*key)(void *user,uint32_t code,uint32_t down);               /* a key message of the window */
    void (*pad)(void *user,float x,float y,uint32_t buttons);          /* the controlled gamepad: its left stick and buttons */
    void (*touch)(void *user,uint32_t kind,uint32_t x,uint32_t y);     /* FGO_POINTER_*, 0..65535 */
    void (*captures)(uint32_t stride,uint32_t burst);                  /* private captures of the next images */
    uint64_t (*now_ns)(void);
    uint64_t (*actor)(void *user,void *cpu,float *distance);           /* the player's own in a battle, and how far its target is */
    void *user;
    uint32_t passive;                                                  /* walks up to the enemies and takes their blows */
} fgo_player_host;
typedef struct fgo_player fgo_player;
fgo_player *fgo_player_create(const fgo_player_host *);
void fgo_player_destroy(fgo_player *);
void fgo_player_step(fgo_player *,void *cpu,const fgo_player_pass *);  /* once per pass, before the input is read */
#ifdef __cplusplus
}
#endif
#endif
