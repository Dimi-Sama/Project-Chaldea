#ifndef FGO_GUEST_MENU_H
#define FGO_GUEST_MENU_H
#include <stdint.h>
#include "graphics.h"
#include "pc_frontend.h"
#include "master_session.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The PC's menu inside the game: what it asks of the saves, the loading screen before it, its picture in every image, and the
   Master that the game's own registration made. One thread: the game's main thread. */
typedef struct {
    void (*log)(const char *text);
    void (*stage)(const char *line);                          /* a line for the launcher, which waits for the start's steps */
    uint32_t (*passes)(void);                                 /* of the game, until now */
    uint64_t (*presents)(void);                               /* images shown until now */
    uint64_t (*now)(void);                                    /* ns */
    uint64_t (*date)(void);                                   /* seconds since 1970 */
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);    /* of any address, at most 16 bytes. 0: it cannot be read */
    uint32_t (*mode)(uint32_t main_sub[2]);                   /* of the game. 0: unknown */
    void (*reader)(uint32_t taken);                           /* the card reader, which other threads ask too, is held or let go */
    void (*begin)(uint32_t profile_id);                       /* a session with this local profile: the last one is forgotten */
    void (*end)(void);
    void (*registration)(const char *name,uint32_t look);     /* the game's registration is to be answered with these */
    void (*check_name)(const char *name);
    void (*open_settings)(void);
    void (*quit)(void);
    void (*ui_event)(uint32_t event);
    uint64_t (*selector)(void);                               /* the game's entry selector of this session, or 0 */
    uint32_t (*windows)(void);                                /* the menu's screens are open as windows of the game */
    fgo_master_session *session;                              /* null: no menu */
    const fgo_arcade_storage *master;                         /* where the player's records are kept */
    const uint64_t *card_entry;                               /* the task of the registration, once it was seen */
    uint32_t screens;                                         /* 1: the menu's screens are windows of the game; above: a test's */
} fgo_menu_host;
typedef struct fgo_menu fgo_menu;
fgo_menu *fgo_menu_create(const fgo_menu_host *);
void fgo_menu_destroy(fgo_menu *);                            /* after its front end */
fgo_frontend *fgo_menu_open(fgo_menu *,const char *platform,const char *build);   /* the caller's to destroy */
/* Once per image: under the other layers of FRAME, if there are LAYERS. view: 0 when it is not known yet */
void fgo_menu_present(fgo_menu *,fgo_frontend *,uint64_t now_ns,uint32_t layers,uint32_t view_w,uint32_t view_h,fgo_overlay_frame *frame);
void fgo_menu_master(fgo_menu *);                             /* the game is at a place where its registration may have ended */
#ifdef __cplusplus
}
#endif
#endif
