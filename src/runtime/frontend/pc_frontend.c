#include "pc_frontend.h"
#include "ui_canvas.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ================================================================ model */
enum { SCR_MAIN, SCR_LOAD, SCR_ABOUT, SCR_CREATE };
enum { DLG_NONE, DLG_NEW, DLG_DELETE, DLG_EXIT, DLG_MESSAGE };
enum { M_CONTINUE, M_NEW, M_LOAD, M_SETTINGS, M_ABOUT, M_EXIT, M_COUNT };
enum { LB_PLAY, LB_DELETE, LB_BACK, LB_COUNT };
/* Master creation (PC Rebirth V0.2): save slot -> name -> appearance -> confirmation */
enum { CR_SLOT, CR_NAME, CR_LOOK, CR_CONFIRM };
enum { OSK_PAGE, OSK_SPACE, OSK_DELETE, OSK_DONE, OSK_ACTIONS };
enum { HIT_MAIN = 1, HIT_SLOT, HIT_LOAD_BUTTON, HIT_DIALOG, HIT_BACK, HIT_CANCEL_START,
       HIT_CREATE_SLOT, HIT_FIELD, HIT_OSK_KEY, HIT_OSK_ACTION, HIT_LOOK, HIT_CREATE_BUTTON };
enum { MAX_SLOTS = 32, MAX_HITS = 160 };
static const char *const main_names[M_COUNT] = {"Continue", "New Game", "Load Game", "Settings", "About", "Exit Game"};
static const char *const load_button_names[LB_COUNT] = {"Play", "Delete", "Back"};
static const char *const screen_names[] = {"main", "load", "about", "create"};
static const char *const step_names[] = {"slot", "name", "appearance", "confirm"};
static const char *const step_titles[] = {"Save slot", "Name", "Appearance", "Confirm"};
static const char *const osk_action_names[OSK_ACTIONS] = {"Page", "Space", "Delete", "Done"};
static const char *const look_names[2] = {"Male", "Female"};
static const char *const dialog_names[] = {"none", "new", "delete", "exit", "message"};
static const char *const phase_names[] = {"menu", "starting", "in-game", "closing"};

typedef struct { int32_t x, y, w, h; int kind, index; } hit;
struct fgo_frontend {
    fgo_frontend_desc desc; char platform[64], build[96], root[512];
    fgo_frontend_phase phase;
    int screen, dialog, dialog_focus, dialog_target;
    int main_focus, slot_focus, slot_scroll, load_button;
    fgo_profile_info slots[MAX_SLOTS]; uint32_t slot_count; int continue_slot;
    char notice[240]; uint64_t notice_until, now;
    char dialog_title[96], dialog_body[480];
    char playing_id[FGO_PROFILE_ID_BYTES], playing_name[96];
    uint32_t game_main, game_seen, attract_seen; uint64_t start_ns;
    int hide_selector; uint64_t session_ns; /* 1 a registered Master: the original selector stays behind "Starting";
                                               2 a Master created here: the original registration stays behind it */
    /* Master creation */
    int cr_step, cr_slot_focus, cr_slot, cr_from_load, cr_field, cr_look, cr_button, cr_checking;
    char cr_problem[240];
    fgo_name_field cr_name;
    int osk_page, osk_row, osk_col;   /* osk_row == fgo_osk_rows(page): the action row, osk_col = its action */
    uint32_t selector;   /* the original selector's state + 1 while a session starts, 0 = not known */
    int nav_dir; uint64_t nav_next; uint32_t pad_prev; int pad_input; /* last input came from a gamepad */
    /* drawing */
    uint32_t vw, vh; float k; fgo_ui_font f_title, f_head, f_body, f_small;
    uint32_t *px; size_t cap; uint64_t version; int dirty;
    hit hits[MAX_HITS]; int hit_count;
    int external;   /* an engine renderer draws the native screens (fgo_frontend_set_external) */
    /* the loading screen (fgo_frontend_loading) */
    int loading; uint32_t load_state, load_sig; uint32_t *bar_px; size_t bar_cap; uint64_t bar_version;
    fgo_frontend_counters counters;
};

/* ================================================================ helpers */
static void ui(const fgo_frontend *f, uint32_t event) { if (f->desc.host.ui_event) f->desc.host.ui_event(f->desc.host.user, event); }
/* everything a direction can move: a change means the focus moved (the move cue) */
static uint64_t focus_sig(const fgo_frontend *f) {
    uint64_t h = 1469598103934665603ull;
    const int v[] = {f->screen, f->dialog, f->dialog_focus, f->main_focus, f->slot_focus, f->load_button, f->cr_step, f->cr_slot_focus,
                     f->cr_field, f->cr_look, f->cr_button, f->osk_page, f->osk_row, f->osk_col, (int)f->cr_name.cursor};
    for (size_t i = 0; i < sizeof v / sizeof *v; ++i) h = (h ^ (uint64_t)(uint32_t)v[i]) * 1099511628211ull;
    return h;
}
static void set_notice(fgo_frontend *f, const char *text, uint64_t seconds) {
    snprintf(f->notice, sizeof f->notice, "%s", text); f->notice_until = f->now + seconds * 1000000000ull; f->dirty = 1;
}
static int playable(const fgo_profile_info *s) { return s->state != FGO_PROFILE_DAMAGED && !s->in_use; }
static void slot_name(const fgo_profile_info *s, char *out, size_t n) {
    if (s->master_name[0]) snprintf(out, n, "%s", s->master_name);
    else if (s->state == FGO_PROFILE_EMPTY) snprintf(out, n, "%s", s->label[0] ? s->label : "New Master");
    else snprintf(out, n, "%s", s->label[0] ? s->label : s->id);
}
static void date_text(uint64_t unix_time, char *out, size_t n) {
    if (!unix_time) { snprintf(out, n, "-"); return; }
    time_t t = (time_t)unix_time; struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &t)) { snprintf(out, n, "-"); return; }
#else
    if (!localtime_r(&t, &tm)) { snprintf(out, n, "-"); return; }
#endif
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
}
static void duration_text(uint64_t s, char *out, size_t n) {
    if (s >= 3600) snprintf(out, n, "%llu h %02llu min", (unsigned long long)(s / 3600), (unsigned long long)(s / 60 % 60));
    else if (s < 60) snprintf(out, n, "< 1 min");
    else snprintf(out, n, "%llu min", (unsigned long long)(s / 60));
}
static void slot_detail(const fgo_profile_info *s, char *out, size_t n) {
    char created[32], played[32], time_played[32]; size_t at = 0;
    date_text(s->created_unix, created, sizeof created); date_text(s->last_played_unix, played, sizeof played);
    duration_text(s->play_seconds, time_played, sizeof time_played);
    out[0] = 0;
    switch (s->state) {
    case FGO_PROFILE_EMPTY: at += (size_t)snprintf(out + at, n - at, "Not registered yet: the game's registration starts with it"); break;
    case FGO_PROFILE_PROVISIONAL: at += (size_t)snprintf(out + at, n - at, "Registration not finished"); break;
    case FGO_PROFILE_REGISTERED: at += (size_t)snprintf(out + at, n - at, "%u card%s (%u issued)", s->card_count, s->card_count == 1 ? "" : "s", s->issued_count); break;
    default: at += (size_t)snprintf(out + at, n - at, "Damaged: %s", s->problem[0] ? s->problem : "a record does not verify"); break;
    }
    if (at < n && s->state != FGO_PROFILE_DAMAGED) {
        at += (size_t)snprintf(out + at, n - at, "  \xc2\xb7  Created %s", created);
        if (at < n && s->last_played_unix) at += (size_t)snprintf(out + at, n - at, "  \xc2\xb7  Last played %s", played);
        if (at < n && s->play_seconds) snprintf(out + at, n - at, "  \xc2\xb7  %s", time_played);
    }
}
static void refresh_slots(fgo_frontend *f) {
    uint32_t count = 0;
    f->slot_count = 0; f->continue_slot = -1;
    if (f->desc.host.list && f->desc.host.list(f->desc.host.user, f->slots, MAX_SLOTS, &count) == FGO_OK) f->slot_count = count < MAX_SLOTS ? count : MAX_SLOTS;
    /* Continue: the playable registered (or unfinished) Master played most recently, else the newest one */
    for (uint32_t i = 0; i < f->slot_count; ++i) {
        const fgo_profile_info *s = &f->slots[i];
        if (!playable(s) || (s->state != FGO_PROFILE_REGISTERED && s->state != FGO_PROFILE_PROVISIONAL)) continue;
        if (f->continue_slot < 0) { f->continue_slot = (int)i; continue; }
        const fgo_profile_info *c = &f->slots[f->continue_slot];
        if (s->last_played_unix > c->last_played_unix || (s->last_played_unix == c->last_played_unix && s->created_unix >= c->created_unix)) f->continue_slot = (int)i;
    }
    if (f->slot_focus > (int)f->slot_count) f->slot_focus = (int)f->slot_count;
    f->dirty = 1;
}
static int main_enabled(const fgo_frontend *f, int item) {
    if (item == M_CONTINUE) return f->continue_slot >= 0;
    if (item == M_SETTINGS) return f->desc.host.open_settings != NULL;
    return 1;
}
static void open_dialog(fgo_frontend *f, int kind, const char *title, const char *body, int focus) {
    f->dialog = kind; f->dialog_focus = focus;
    snprintf(f->dialog_title, sizeof f->dialog_title, "%s", title); snprintf(f->dialog_body, sizeof f->dialog_body, "%s", body);
    f->dirty = 1;
}
static void message(fgo_frontend *f, const char *title, const char *body) { open_dialog(f, DLG_MESSAGE, title, body, 0); ui(f, FGO_UI_EVENT_ERROR); }

/* ================================================================ actions */
static void play_slot(fgo_frontend *f, const fgo_profile_info *s) {
    char why[200] = "";
    if (!playable(s)) { message(f, "This Master cannot be played", s->in_use ? "Another game process is using this save." :
                                "Its save does not verify. It is kept unchanged; restore one of its backups with the profiles tool."); return; }
    if (!f->desc.host.play || f->desc.host.play(f->desc.host.user, s->id, why, sizeof why) != FGO_OK) {
        ++f->counters.play_refusals; message(f, "The save could not be opened", why[0] ? why : "The Master's save could not be opened."); refresh_slots(f); return; }
    snprintf(f->playing_id, sizeof f->playing_id, "%s", s->id); slot_name(s, f->playing_name, sizeof f->playing_name);
    f->phase = FGO_FRONTEND_STARTING; f->selector = 0; f->start_ns = f->now; f->dialog = DLG_NONE; f->notice[0] = 0; f->dirty = 1;
    f->hide_selector = s->state == FGO_PROFILE_REGISTERED; f->session_ns = 0;
}
static void create_and_play(fgo_frontend *f) {
    char id[FGO_PROFILE_ID_BYTES] = "";
    if (!f->desc.host.create || f->desc.host.create(f->desc.host.user, id) != FGO_OK) { message(f, "No new save", "A new Master save could not be created in the profiles folder."); return; }
    ++f->counters.slots_created;
    refresh_slots(f);
    for (uint32_t i = 0; i < f->slot_count; ++i) if (!strcmp(f->slots[i].id, id)) { play_slot(f, &f->slots[i]); return; }
    message(f, "No new save", "The new save was created but cannot be found again.");
}
/* ---------------------------------------------------------------- Master creation */
static int slot_creatable(const fgo_profile_info *s) { return s->state == FGO_PROFILE_EMPTY && !s->in_use; }
/* preset = index of the slot to create in (from Load Game), or -1: the player chooses on the first step */
static void enter_create(fgo_frontend *f, int preset, int from_load) {
    refresh_slots(f);
    f->screen = SCR_CREATE; f->dialog = DLG_NONE; f->cr_from_load = from_load && preset >= 0 ? 2 : from_load; f->cr_checking = 0; f->cr_problem[0] = 0;
    fgo_name_clear(&f->cr_name); f->cr_field = !f->pad_input; f->osk_page = FGO_OSK_LATIN; f->osk_row = 0; f->osk_col = 0;
    f->cr_look = FGO_MASTER_LOOK_MALE; f->cr_button = 0;
    if (preset >= 0 && preset < (int)f->slot_count) {
        const fgo_profile_info *s = &f->slots[preset];
        f->cr_slot = preset; f->cr_step = CR_NAME;
        if (s->master_name[0]) fgo_name_insert_utf8(&f->cr_name, s->master_name, NULL); /* an unfinished registration's name */
    } else {
        f->cr_slot = -1; f->cr_step = CR_SLOT; f->cr_slot_focus = (int)f->slot_count;  /* the "new save slot" row */
        for (uint32_t i = 0; i < f->slot_count; ++i) if (slot_creatable(&f->slots[i])) { f->cr_slot_focus = (int)i; break; }
    }
    f->dirty = 1;
}
/* cr_from_load: 0 from the main menu, 1 from Load Game's "create" row, 2 from Load Game with its slot already chosen */
static void create_back(fgo_frontend *f) {
    f->cr_problem[0] = 0; f->cr_checking = 0; f->cr_button = 0; f->dirty = 1;
    if (f->cr_step == CR_SLOT || (f->cr_step == CR_NAME && f->cr_from_load == 2)) { f->screen = f->cr_from_load ? SCR_LOAD : SCR_MAIN; return; }
    f->cr_step = f->cr_step - 1;
}
static void create_choose_slot(fgo_frontend *f, int row) {
    if (row == (int)f->slot_count) { f->cr_slot = -1; f->cr_step = CR_NAME; f->cr_field = !f->pad_input; f->dirty = 1; return; }
    if (row < 0 || row >= (int)f->slot_count) return;
    const fgo_profile_info *s = &f->slots[row];
    if (!slot_creatable(s)) {
        char name[96], body[300]; slot_name(s, name, sizeof name);
        snprintf(body, sizeof body, s->in_use ? "This save is in use by another game process." :
                 "This slot holds %s. Choose an empty slot or a new one: an existing Master is never overwritten.", name);
        message(f, "Slot in use", body); return; }
    f->cr_slot = row; f->cr_step = CR_NAME; f->cr_field = !f->pad_input; f->dirty = 1;
}
static void name_problem(fgo_frontend *f, fgo_name_problem p, uint32_t bad) {
    if (p == FGO_NAME_CHARACTER && bad) {
        char c[5] = {0}; fgo_utf8_put(bad, c);
        snprintf(f->cr_problem, sizeof f->cr_problem, "\"%s\" cannot be used in a Master name: kana, letters (with accents), digits and common symbols only.", c);
    } else snprintf(f->cr_problem, sizeof f->cr_problem, "%s", fgo_name_problem_text(p));
    f->dirty = 1;
}
/* the name step's Done: the module's rules, then the game's own checks through the host */
static void name_done(fgo_frontend *f) {
    uint32_t bad = 0; const fgo_name_problem p = fgo_name_check(&f->cr_name, &bad);
    if (p != FGO_NAME_OK) { ++f->counters.names_refused; name_problem(f, p, bad); return; }
    f->cr_problem[0] = 0;
    if (f->desc.host.check_name) {
        char name[FGO_MASTER_NAME_UTF8_BYTES]; fgo_name_utf8(&f->cr_name, name, sizeof name);
        f->cr_checking = 1; f->dirty = 1;
        f->desc.host.check_name(f->desc.host.user, name);   /* may answer at once */
        return; }
    f->cr_step = CR_LOOK; f->dirty = 1;
}
void fgo_frontend_name_checked(fgo_frontend *f, uint64_t now, fgo_name_problem result) {
    if (!f || !f->cr_checking) return;
    f->now = now; f->cr_checking = 0; f->dirty = 1;
    if (f->screen != SCR_CREATE || f->cr_step != CR_NAME) return;
    if (result != FGO_NAME_OK) { ++f->counters.names_refused; name_problem(f, result, 0); return; }
    f->cr_step = CR_LOOK;
}
static void create_master(fgo_frontend *f) {
    char name[FGO_MASTER_NAME_UTF8_BYTES], slot[FGO_PROFILE_ID_BYTES] = "", why[240] = "";
    fgo_name_utf8(&f->cr_name, name, sizeof name);
    const char *use = f->cr_slot >= 0 && f->cr_slot < (int)f->slot_count ? f->slots[f->cr_slot].id : "";
    if (!f->desc.host.create_master) { message(f, "Not available", "This build cannot create a Master from this screen."); return; }
    if (f->desc.host.create_master(f->desc.host.user, use, name, (uint32_t)f->cr_look, slot, why, sizeof why) != FGO_OK) {
        message(f, "The Master was not created", why[0] ? why : "The new save could not be prepared. Nothing was changed.");
        refresh_slots(f); return; }
    ++f->counters.masters_created; if (!use[0]) ++f->counters.slots_created;
    snprintf(f->playing_id, sizeof f->playing_id, "%s", use[0] ? use : slot); snprintf(f->playing_name, sizeof f->playing_name, "%s", name);
    f->phase = FGO_FRONTEND_STARTING; f->selector = 0; f->start_ns = f->now; f->dialog = DLG_NONE; f->notice[0] = 0; f->dirty = 1;
    f->hide_selector = 2; f->session_ns = 0; f->screen = SCR_MAIN;
}
/* the next page, on the action row or on a key as before (the pages have different numbers of rows) */
static void osk_turn_page(fgo_frontend *f) {
    const int actions = f->osk_row >= fgo_osk_rows(f->osk_page);
    f->osk_page = (f->osk_page + 1) % FGO_OSK_PAGES;
    const int rows = fgo_osk_rows(f->osk_page);
    if (actions) f->osk_row = rows; else if (f->osk_row >= rows) f->osk_row = rows - 1;
}
/* the on-screen keyboard: a character cell or an action */
static void osk_press(fgo_frontend *f) {
    const int rows = fgo_osk_rows(f->osk_page);
    f->cr_problem[0] = 0; f->dirty = 1;
    if (f->osk_row < rows) {
        const uint32_t cp = fgo_osk_cell(f->osk_page, f->osk_row, f->osk_col);
        if (cp && fgo_name_insert(&f->cr_name, cp) == 0) snprintf(f->cr_problem, sizeof f->cr_problem, "A Master name has at most %d characters.", FGO_MASTER_NAME_MAX_CHARS);
        return; }
    switch (f->osk_col) {
    case OSK_PAGE: osk_turn_page(f); break;
    case OSK_SPACE: if (fgo_name_insert(&f->cr_name, 0x3000) == 0) snprintf(f->cr_problem, sizeof f->cr_problem, "A Master name has at most %d characters.", FGO_MASTER_NAME_MAX_CHARS); break;
    case OSK_DELETE: fgo_name_backspace(&f->cr_name); break;
    case OSK_DONE: name_done(f); break;
    }
}
static void osk_nav(fgo_frontend *f, int dir) {
    const int rows = fgo_osk_rows(f->osk_page);
    f->cr_field = 0; f->dirty = 1;
    if (dir == 1) { if (f->osk_row == 0) { f->cr_field = 1; return; }
        if (f->osk_row == rows) f->osk_col = f->osk_col * FGO_OSK_COLUMNS / OSK_ACTIONS;
        --f->osk_row; }
    else if (dir == 2) { if (f->osk_row < rows) { ++f->osk_row; if (f->osk_row == rows) f->osk_col = f->osk_col * OSK_ACTIONS / FGO_OSK_COLUMNS; } }
    else { const int n = f->osk_row == rows ? OSK_ACTIONS : FGO_OSK_COLUMNS; f->osk_col = (f->osk_col + (dir == 3 ? n - 1 : 1)) % n; }
}
static void create_nav(fgo_frontend *f, int dir) {
    f->dirty = 1;
    switch (f->cr_step) {
    case CR_SLOT: { const int rows = (int)f->slot_count + 1;
        if (dir == 1) f->cr_slot_focus = (f->cr_slot_focus + rows - 1) % rows; else if (dir == 2) f->cr_slot_focus = (f->cr_slot_focus + 1) % rows; break; }
    case CR_NAME:
        if (f->cr_field && (dir == 3 || dir == 4)) { fgo_name_move(&f->cr_name, dir == 3 ? -1 : 1); break; }
        if (f->cr_field && dir == 1) break;
        if (f->cr_field && dir == 2) { f->cr_field = 0; break; }
        osk_nav(f, dir); break;
    case CR_LOOK: if (dir == 3 || dir == 4) f->cr_look ^= 1; else if (dir == 2) f->cr_button = 2; else if (dir == 1) f->cr_button = 0; break;
    case CR_CONFIRM: if (dir >= 1) f->cr_button ^= 1; break;
    }
}
static void create_confirm(fgo_frontend *f) {
    f->dirty = 1;
    if (f->cr_checking) return;
    switch (f->cr_step) {
    case CR_SLOT: create_choose_slot(f, f->cr_slot_focus); break;
    case CR_NAME: if (f->cr_field) name_done(f); else osk_press(f); break;
    case CR_LOOK: if (f->cr_button == 2) create_back(f); else { f->cr_step = CR_CONFIRM; f->cr_button = 0; } break;
    case CR_CONFIRM: if (f->cr_button == 0) create_master(f); else create_back(f); break;
    }
}
static void cancel_start(fgo_frontend *f) {
    if (f->phase != FGO_FRONTEND_STARTING || f->game_main == 2) return;
    if (f->desc.host.session_ended) f->desc.host.session_ended(f->desc.host.user);
    f->phase = FGO_FRONTEND_MENU; ++f->counters.starts_cancelled; refresh_slots(f);
    set_notice(f, "Start cancelled.", 4);
}
static void activate_main(fgo_frontend *f, int item) {
    if (!main_enabled(f, item)) return;
    switch (item) {
    case M_CONTINUE: play_slot(f, &f->slots[f->continue_slot]); break;
    case M_NEW:
        if (f->desc.host.create_master) enter_create(f, -1, 0);
        else open_dialog(f, DLG_NEW, "New Game",
            "A new Master save is created on this computer. The game's own first steps follow: the terms of use, then your "
            "Master's gender and name, the first summon and the battle tutorial. No card or account is needed.", 0);
        break;
    case M_LOAD: f->screen = SCR_LOAD; refresh_slots(f); if (f->continue_slot >= 0) f->slot_focus = f->continue_slot; f->load_button = LB_PLAY; break;
    case M_SETTINGS: if (f->desc.host.open_settings) f->desc.host.open_settings(f->desc.host.user); break;
    case M_ABOUT: f->screen = SCR_ABOUT; break;
    case M_EXIT: open_dialog(f, DLG_EXIT, "Exit Game", "Close Project Chaldea?", 1); break;
    }
    f->dirty = 1;
}
static void dialog_choose(fgo_frontend *f, int button) {
    const int kind = f->dialog; f->dialog = DLG_NONE; f->dirty = 1;
    if (kind == DLG_MESSAGE) return;
    if (button != 0) return; /* the second button is Cancel */
    if (kind == DLG_NEW) create_and_play(f);
    else if (kind == DLG_EXIT) { f->phase = FGO_FRONTEND_CLOSING; if (f->desc.host.quit) f->desc.host.quit(f->desc.host.user); }
    else if (kind == DLG_DELETE && f->dialog_target >= 0 && f->dialog_target < (int)f->slot_count) {
        char where[600] = "", text[700]; const fgo_profile_info *s = &f->slots[f->dialog_target];
        if (f->desc.host.remove && f->desc.host.remove(f->desc.host.user, s->id, where, sizeof where) == FGO_OK) {
            ++f->counters.slots_removed; snprintf(text, sizeof text, "Save moved to %s", where); set_notice(f, text, 8); }
        else message(f, "Not deleted", "The save is in use or could not be moved. Nothing was changed.");
        refresh_slots(f);
    }
}
static void load_activate(fgo_frontend *f, int button) {
    if (f->slot_focus == (int)f->slot_count) { /* the "new Master" row */
        if (button == LB_BACK) { f->screen = SCR_MAIN; f->dirty = 1; return; }
        if (button == LB_PLAY) { if (f->desc.host.create_master) enter_create(f, -1, 1); else activate_main(f, M_NEW); }
        return; }
    if (button == LB_BACK) { f->screen = SCR_MAIN; f->dirty = 1; return; }
    if (f->slot_focus < 0 || f->slot_focus >= (int)f->slot_count) return;
    const fgo_profile_info *s = &f->slots[f->slot_focus];
    /* a save without a registered Master is completed in the PC creation screen */
    if (button == LB_PLAY && f->desc.host.create_master && playable(s) && s->state != FGO_PROFILE_REGISTERED) { enter_create(f, f->slot_focus, 1); return; }
    if (button == LB_PLAY) play_slot(f, s);
    else if (button == LB_DELETE) {
        char name[96], body[400]; slot_name(s, name, sizeof name);
        if (s->in_use) { message(f, "Not deleted", "Another game process is using this save."); return; }
        f->dialog_target = f->slot_focus;
        snprintf(body, sizeof body, "Delete %s? The save is moved to the \".deleted\" folder of the profiles folder; nothing is erased "
                 "and it can be put back from there.", name);
        open_dialog(f, DLG_DELETE, "Delete Master", body, 1);
    }
}
/* direction: 1 up 2 down 3 left 4 right; confirm / back */
static void nav_move(fgo_frontend *f, int dir);
static void nav(fgo_frontend *f, int dir) {
    const uint64_t before = focus_sig(f); nav_move(f, dir);
    if (focus_sig(f) != before) ui(f, FGO_UI_EVENT_MOVE);
}
static void nav_move(fgo_frontend *f, int dir) {
    if (f->phase != FGO_FRONTEND_MENU) return;
    f->dirty = 1;
    if (f->dialog) { const int buttons = f->dialog == DLG_MESSAGE ? 1 : 2; if (dir >= 1) f->dialog_focus = (f->dialog_focus + 1) % buttons; return; }
    if (f->screen == SCR_MAIN) {
        if (dir != 1 && dir != 2) return;
        int i = f->main_focus;
        for (int n = 0; n < M_COUNT; ++n) { i = (i + (dir == 1 ? M_COUNT - 1 : 1)) % M_COUNT; if (main_enabled(f, i)) break; }
        f->main_focus = i;
    } else if (f->screen == SCR_CREATE) { create_nav(f, dir);
    } else if (f->screen == SCR_LOAD) {
        const int rows = (int)f->slot_count + 1;
        if (dir == 1) f->slot_focus = (f->slot_focus + rows - 1) % rows;
        else if (dir == 2) f->slot_focus = (f->slot_focus + 1) % rows;
        else if (dir == 3) f->load_button = (f->load_button + LB_COUNT - 1) % LB_COUNT;
        else if (dir == 4) f->load_button = (f->load_button + 1) % LB_COUNT;
    }
}
static void confirm(fgo_frontend *f) {
    if (f->phase != FGO_FRONTEND_MENU) return;
    ui(f, FGO_UI_EVENT_CONFIRM);
    if (f->dialog) { dialog_choose(f, f->dialog_focus); return; }
    if (f->screen == SCR_MAIN) activate_main(f, f->main_focus);
    else if (f->screen == SCR_LOAD) load_activate(f, f->load_button);
    else if (f->screen == SCR_CREATE) create_confirm(f);
    else f->screen = SCR_MAIN;
    f->dirty = 1;
}
static void back(fgo_frontend *f) {
    if (f->phase == FGO_FRONTEND_STARTING) { if (f->game_main != 2) ui(f, FGO_UI_EVENT_CANCEL); cancel_start(f); return; }
    if (f->phase != FGO_FRONTEND_MENU) return;
    if (f->dialog || f->screen != SCR_MAIN || f->main_focus != M_EXIT) ui(f, FGO_UI_EVENT_CANCEL);
    if (f->dialog) { f->dialog = DLG_NONE; f->dirty = 1; return; }
    if (f->screen == SCR_CREATE) { create_back(f); return; }
    if (f->screen != SCR_MAIN) { f->screen = SCR_MAIN; f->dirty = 1; return; }
    f->main_focus = M_EXIT; f->dirty = 1;
}

/* ================================================================ lifecycle */
fgo_frontend *fgo_frontend_create(const fgo_frontend_desc *d) {
    if (!d) return NULL;
    fgo_frontend *f = (fgo_frontend *)calloc(1, sizeof *f);
    if (!f) return NULL;
    f->desc = *d;
    snprintf(f->platform, sizeof f->platform, "%s", d->platform ? d->platform : "?");
    snprintf(f->build, sizeof f->build, "%s", d->build ? d->build : "?");
    snprintf(f->root, sizeof f->root, "%s", d->profiles_root ? d->profiles_root : "");
    f->desc.platform = f->desc.build = f->desc.profiles_root = NULL;
    f->phase = FGO_FRONTEND_MENU; f->dialog_target = -1; f->dirty = 1; f->load_state = FGO_FRONTEND_NO_STATE;
    refresh_slots(f);
    f->main_focus = f->continue_slot >= 0 ? M_CONTINUE : M_NEW;
    return f;
}
void fgo_frontend_destroy(fgo_frontend *f) {
    if (!f) return;
    fgo_ui_font_free(&f->f_title); fgo_ui_font_free(&f->f_head); fgo_ui_font_free(&f->f_body); fgo_ui_font_free(&f->f_small);
    free(f->px); free(f->bar_px); free(f);
}
fgo_frontend_phase fgo_frontend_get_phase(const fgo_frontend *f) { return f ? f->phase : FGO_FRONTEND_IN_GAME; }
int fgo_frontend_visible(const fgo_frontend *f) { return f && (f->phase == FGO_FRONTEND_MENU || f->phase == FGO_FRONTEND_STARTING); }
int fgo_frontend_wants_start(const fgo_frontend *f) { return f && f->phase == FGO_FRONTEND_STARTING; }
void fgo_frontend_get_counters(const fgo_frontend *f, fgo_frontend_counters *c) { if (f && c) *c = f->counters; }

void fgo_frontend_session_ready(fgo_frontend *f, uint64_t now) {
    if (!f || f->phase != FGO_FRONTEND_STARTING || f->game_main != 2) return;
    f->now = now; f->phase = FGO_FRONTEND_IN_GAME; ++f->counters.sessions_started; f->dirty = 1;
}
void fgo_frontend_game(fgo_frontend *f, uint64_t now, uint32_t valid, uint32_t main_mode, uint32_t sub_mode) {
    if (!f) return;
    f->now = now;
    if (!valid) return;
    const uint32_t before = f->game_main; f->game_main = main_mode; f->game_seen = 1;
    if (main_mode != before && fgo_frontend_visible(f)) f->dirty = 1; /* the Starting panel's Cancel follows the mode */
    if (main_mode >= 1 && !f->attract_seen) { f->attract_seen = 1; f->dirty = 1; }
    if (main_mode == 6 && f->phase != FGO_FRONTEND_CLOSING) { f->phase = FGO_FRONTEND_CLOSING; f->dirty = 1; return; }
    switch (f->phase) {
    case FGO_FRONTEND_STARTING:
        /* A registered Master's selector (card read, "continue as this player") needs no input: the host answers both, so
           it stays behind the Starting panel until the host reports the selector finished, at most 20 s. A Master created
           in the PC creation screen: the host answers the original registration with the player's choices, behind the
           panel until it reports the first summon, at most 90 s. A new Master started without the creation screen sees
           the selector at once: the original registration is played there. */
        if (main_mode == 2) {
            if (!f->session_ns) f->session_ns = now ? now : 1;
            const uint64_t cover = f->hide_selector == 2 ? FGO_FRONTEND_REGISTRATION_COVER_NS : FGO_FRONTEND_SELECTOR_COVER_NS;
            if (!f->hide_selector || (f->hide_selector == 1 && sub_mode != 7) || now - f->session_ns >= cover) {
                f->phase = FGO_FRONTEND_IN_GAME; ++f->counters.sessions_started; f->dirty = 1; }
        } else if (main_mode == 1 && before == 2) {
            /* the game went back to its attract mode before the session was shown (an unanswered registration step ran out) */
            if (f->desc.host.session_ended) f->desc.host.session_ended(f->desc.host.user);
            f->phase = FGO_FRONTEND_MENU; f->screen = SCR_MAIN; ++f->counters.registrations_unfinished; refresh_slots(f);
            set_notice(f, f->hide_selector == 2 ? "The registration did not finish; the save was kept and can be completed from Load Game."
                                                : "The session ended before it started.", 10);
        }
        break;
    case FGO_FRONTEND_IN_GAME:
        if (main_mode == 1 && before == 2) {
            char text[240];
            if (f->desc.host.session_ended) f->desc.host.session_ended(f->desc.host.user);
            f->phase = FGO_FRONTEND_MENU; f->screen = SCR_MAIN; f->dialog = DLG_NONE; ++f->counters.sessions_ended;
            refresh_slots(f); f->main_focus = f->continue_slot >= 0 ? M_CONTINUE : M_NEW;
            snprintf(text, sizeof text, "Session ended. %s's progress is saved.", f->playing_name);
            set_notice(f, text, 8);
        }
        break;
    default: break;
    }
}

/* ================================================================ input */
int fgo_frontend_key(fgo_frontend *f, uint64_t now, const fgo_host_input_event *e) {
    if (!f || !e || !fgo_frontend_visible(f)) return 0;
    f->now = now;
    if (f->loading) return 1;   /* the loading screen takes no input and the game does not see it either */
    if (e->kind == FGO_HOST_TEXT) {
        if (f->phase != FGO_FRONTEND_MENU || f->dialog || f->screen != SCR_CREATE || f->cr_step != CR_NAME || f->cr_checking) return 1;
        f->pad_input = 0; f->cr_field = 1; f->cr_problem[0] = 0; f->dirty = 1;
        if (e->code < 0x20 || e->code == 0x7f) return 1;              /* control characters come as keys */
        const int r = fgo_name_insert(&f->cr_name, e->code);
        if (r < 0) name_problem(f, FGO_NAME_CHARACTER, e->code);
        else if (r == 0) snprintf(f->cr_problem, sizeof f->cr_problem, "A Master name has at most %d characters.", FGO_MASTER_NAME_MAX_CHARS);
        return 1;
    }
    if (e->kind != FGO_HOST_KEY_DOWN) return 1;
    f->pad_input = 0;
    /* the name step: typed characters arrive as text; only editing and navigation keys act */
    if (f->phase == FGO_FRONTEND_MENU && !f->dialog && f->screen == SCR_CREATE && f->cr_step == CR_NAME) {
        if (f->cr_checking) return 1;
        f->dirty = 1;
        switch (e->code) {
        case FGO_KEY_BACKSPACE: f->cr_problem[0] = 0; fgo_name_backspace(&f->cr_name); f->cr_field = 1; break;
        case FGO_KEY_DELETE: f->cr_problem[0] = 0; fgo_name_delete(&f->cr_name); f->cr_field = 1; break;
        case FGO_KEY_HOME: fgo_name_home(&f->cr_name); f->cr_field = 1; break;
        case FGO_KEY_END: fgo_name_end(&f->cr_name); f->cr_field = 1; break;
        case FGO_KEY_LEFT: create_nav(f, 3); break;
        case FGO_KEY_RIGHT: create_nav(f, 4); break;
        case FGO_KEY_UP: create_nav(f, 1); break;
        case FGO_KEY_DOWN: create_nav(f, 2); break;
        case FGO_KEY_TAB: f->cr_field = !f->cr_field; break;
        case FGO_KEY_ENTER: case FGO_KEY_KP_ENTER: create_confirm(f); break;
        case FGO_KEY_ESCAPE: back(f); break;
        default: break;
        }
        return 1;
    }
    switch (e->code) {
    case FGO_KEY_UP: case FGO_KEY_W: nav(f, 1); break;
    case FGO_KEY_DOWN: case FGO_KEY_S: nav(f, 2); break;
    case FGO_KEY_LEFT: case FGO_KEY_A: nav(f, 3); break;
    case FGO_KEY_RIGHT: case FGO_KEY_D: nav(f, 4); break;
    case FGO_KEY_TAB: nav(f, 4); break;
    case FGO_KEY_ENTER: case FGO_KEY_KP_ENTER: case FGO_KEY_SPACE: confirm(f); break;
    case FGO_KEY_ESCAPE: case FGO_KEY_BACKSPACE: back(f); break;
    case FGO_KEY_DELETE:
        if (f->phase == FGO_FRONTEND_MENU && !f->dialog && f->screen == SCR_LOAD) load_activate(f, LB_DELETE);
        break;
    default: break;
    }
    f->dirty = 1;
    return 1;
}
int fgo_frontend_pointer(fgo_frontend *f, uint64_t now, const fgo_pointer_event *e) {
    if (!f || !e || !fgo_frontend_visible(f)) return 0;
    f->now = now;
    if (f->loading) return 1;
    if (e->kind != FGO_POINTER_DOWN || !f->vw || !f->vh) return 1;
    f->pad_input = 0;
    const int32_t px = (int32_t)((float)e->x / 65535.0f * (float)(f->vw - 1)), py = (int32_t)((float)e->y / 65535.0f * (float)(f->vh - 1));
    for (int i = f->hit_count - 1; i >= 0; --i) { const hit *h = &f->hits[i];
        if (px < h->x || py < h->y || px >= h->x + h->w || py >= h->y + h->h) continue;
        switch (h->kind) {
        case HIT_MAIN: f->main_focus = h->index; activate_main(f, h->index); break;
        case HIT_SLOT: if (f->slot_focus == h->index) load_activate(f, LB_PLAY); else { f->slot_focus = h->index; f->dirty = 1; } break;
        case HIT_LOAD_BUTTON: f->load_button = h->index; load_activate(f, h->index); break;
        case HIT_DIALOG: dialog_choose(f, h->index); break;
        case HIT_BACK: back(f); break;
        case HIT_CANCEL_START: cancel_start(f); break;
        case HIT_CREATE_SLOT: if (f->cr_slot_focus == h->index) create_choose_slot(f, h->index); else f->cr_slot_focus = h->index; break;
        case HIT_FIELD: f->cr_field = 1; break;
        case HIT_OSK_KEY: if (!f->cr_checking) { f->osk_row = h->index / FGO_OSK_COLUMNS; f->osk_col = h->index % FGO_OSK_COLUMNS; f->cr_field = 0; osk_press(f); } break;
        case HIT_OSK_ACTION: if (!f->cr_checking) { f->osk_row = fgo_osk_rows(f->osk_page); f->osk_col = h->index; f->cr_field = 0; osk_press(f); } break;
        case HIT_LOOK: f->cr_look = h->index; f->cr_button = 0; f->cr_step = CR_CONFIRM; break;
        case HIT_CREATE_BUTTON: f->cr_button = h->index; create_confirm(f); break;
        }
        f->dirty = 1;
        return 1;
    }
    return 1;
}
/* 1 up 2 down 3 left 4 right: d-pad or left stick */
static int pad_dir(const fgo_gamepad_state *pad) {
    const uint32_t b = pad->buttons;
    if (b & FGO_PAD_DPAD_UP || pad->left_y > 0.6f) return 1;
    if (b & FGO_PAD_DPAD_DOWN || pad->left_y < -0.6f) return 2;
    if (b & FGO_PAD_DPAD_LEFT || pad->left_x < -0.6f) return 3;
    if (b & FGO_PAD_DPAD_RIGHT || pad->left_x > 0.6f) return 4;
    return 0;
}
void fgo_frontend_pad_sync(fgo_frontend *f, const fgo_gamepad_state *in) {
    if (!f) return;
    const fgo_gamepad_state pad = in && in->connected ? *in : (fgo_gamepad_state){0};
    f->pad_prev = pad.buttons; f->nav_dir = pad_dir(&pad); f->nav_next = UINT64_MAX; /* a held direction waits for its release */
}
void fgo_frontend_pad(fgo_frontend *f, uint64_t now, const fgo_gamepad_state *in) {
    if (!f) return;
    f->now = now;
    const fgo_gamepad_state pad = in && in->connected ? *in : (fgo_gamepad_state){0};
    const uint32_t b = pad.buttons, pressed = b & ~f->pad_prev;
    f->pad_prev = b;
    if (!fgo_frontend_visible(f) || f->loading) { f->nav_dir = 0; return; }
    if (pressed) f->pad_input = 1, f->dirty = 1;
    const int naming = f->phase == FGO_FRONTEND_MENU && !f->dialog && f->screen == SCR_CREATE && f->cr_step == CR_NAME && !f->cr_checking;
    if (pressed & FGO_PAD_A) { if (naming && f->cr_field) f->cr_field = 0; else confirm(f); }
    if (pressed & FGO_PAD_B) back(f);
    if (pressed & FGO_PAD_X && f->phase == FGO_FRONTEND_MENU && !f->dialog && f->screen == SCR_LOAD) load_activate(f, LB_DELETE);
    if (naming) {   /* X erases, Y changes the keyboard page, the shoulders move the caret */
        if (pressed & FGO_PAD_X) { f->cr_problem[0] = 0; fgo_name_backspace(&f->cr_name); }
        if (pressed & FGO_PAD_Y) osk_turn_page(f);
        if (pressed & FGO_PAD_LEFT_SHOULDER) fgo_name_move(&f->cr_name, -1);
        if (pressed & FGO_PAD_RIGHT_SHOULDER) fgo_name_move(&f->cr_name, 1);
    }
    int dir = pad_dir(&pad);
    if (dir != f->nav_dir) { f->nav_dir = dir; f->nav_next = now + 380000000ull; }
    else if (dir && now >= f->nav_next) f->nav_next = now + 120000000ull; else dir = 0;
    if (dir && !(pressed & FGO_PAD_A)) { f->pad_input = 1; nav(f, dir); }   /* what A opened is not moved in by the same press */
}

/* ================================================================ drawing */
static uint32_t col(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return fgo_ui_rgba(r, g, b, a); }
#define GOLD col(232, 196, 120, 255)
#define TEXT col(240, 240, 246, 255)
#define DIM col(160, 166, 184, 255)
static void add_hit(fgo_frontend *f, int32_t x, int32_t y, int32_t w, int32_t h, int kind, int index) {
    if (f->hit_count < MAX_HITS) f->hits[f->hit_count++] = (hit){x, y, w, h, kind, index};
}
static int32_t S(const fgo_frontend *f, float v) { return (int32_t)lroundf(v * f->k); }
/* a button: focused = gold fill; disabled = dim */
static void button(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y, int32_t w, int32_t h, const char *label, const char *detail,
                   int focused, int enabled, int kind, int index) {
    const float r = 8.0f * f->k;
    if (focused) {
        fgo_ui_fill_round(c, x, y, w, h, r, col(214, 172, 92, 245));
        fgo_ui_fill_round(c, x + S(f, 2), y + S(f, 2), w - S(f, 4), h / 2, r, col(244, 214, 150, 90));
    } else {
        fgo_ui_fill_round(c, x, y, w, h, r, col(18, 22, 40, 200));
        fgo_ui_frame_round(c, x, y, w, h, r, fmaxf(1.0f, 1.2f * f->k), col(232, 196, 120, enabled ? 120 : 50));
    }
    const uint32_t tc = focused ? col(24, 18, 10, 255) : enabled ? TEXT : col(110, 114, 130, 255);
    char fitted[160];
    const int32_t lh = f->f_body.cell_h, pad = S(f, 16);
    const int32_t ty = detail && detail[0] ? y + S(f, 7) : y + (h - lh) / 2;
    fgo_ui_text_fit(&f->f_body, label, w - 2 * pad, fitted, sizeof fitted);
    fgo_ui_text(c, &f->f_body, x + pad, ty, fitted, tc);
    if (detail && detail[0]) {
        fgo_ui_text_fit(&f->f_small, detail, w - 2 * pad, fitted, sizeof fitted);
        fgo_ui_text(c, &f->f_small, x + pad, ty + lh + S(f, 3), fitted, focused ? col(60, 44, 20, 255) : DIM);
    }
    if (enabled) add_hit(f, x, y, w, h, kind, index);
}
/* word wrap into at most `max` lines; returns the line count */
static int wrap(const fgo_ui_font *font, const char *text, int32_t width, char lines[][200], int max) {
    int n = 0; char line[200] = ""; const char *p = text;
    while (*p && n < max) {
        const char *sp = strchr(p, ' '); size_t len = sp ? (size_t)(sp - p) : strlen(p);
        char word[200]; if (len >= sizeof word) len = sizeof word - 1; memcpy(word, p, len); word[len] = 0;
        char trial[400]; snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
        if (line[0] && fgo_ui_text_width(font, trial) > width) { snprintf(lines[n++], 200, "%s", line); snprintf(line, sizeof line, "%s", word); }
        else snprintf(line, sizeof line, "%s", trial);
        p += len; while (*p == ' ') ++p;
    }
    if (line[0] && n < max) snprintf(lines[n++], 200, "%s", line);
    return n;
}
static void backdrop(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t w = c->w, h = c->h;
    /* The original attract's pictures stay faintly visible on the right; the left side carries the menu. Its top and bottom
       bands are covered: they hold the arcade's own notices (credit display, device warnings, "touch the screen"). */
    for (int32_t x = 0; x < w; x += 2) {
        const float t = (float)x / (float)w; float a = t < 0.40f ? 238.0f : t > 0.80f ? 168.0f : 238.0f - (t - 0.40f) / 0.40f * 70.0f;
        fgo_ui_fill_rect(c, x, 0, 2, h, col(6, 8, 20, (uint32_t)a));
    }
    const int32_t band = (int32_t)((float)h * 0.20f), fade = (int32_t)((float)h * 0.06f);
    fgo_ui_fill_rect(c, 0, 0, w, band, col(6, 8, 20, 250));
    for (int32_t y = 0; y < fade; y += 2) fgo_ui_fill_rect(c, 0, band + y, w, 2, col(6, 8, 20, (uint32_t)(250.0f * (1.0f - (float)y / (float)fade))));
    const int32_t low = h - (int32_t)((float)h * 0.15f);
    for (int32_t y = 0; y < fade; y += 2) fgo_ui_fill_rect(c, 0, low - fade + y, w, 2, col(6, 8, 20, (uint32_t)(250.0f * (float)y / (float)fade)));
    fgo_ui_fill_rect(c, 0, low, w, h - low, col(6, 8, 20, 250));
    const int32_t fh = S(f, 48);
    fgo_ui_fill_rect(c, 0, h - fh, w, fh, col(4, 6, 14, 170));
    fgo_ui_fill_rect(c, 0, h - fh, w, f->k >= 1.5f ? 2 : 1, col(232, 196, 120, 110));
}
static void title(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y) {
    fgo_ui_text_shadow(c, &f->f_title, x, y, "FATE/GRAND ORDER ARCADE", TEXT);
    const int32_t ty = y + f->f_title.cell_h + S(f, 6);
    fgo_ui_text_shadow(c, &f->f_head, x + S(f, 2), ty, "PROJECT CHALDEA", GOLD);
    const int32_t lw = fgo_ui_text_width(&f->f_title, "FATE/GRAND ORDER ARCADE");
    fgo_ui_fill_rect(c, x, ty + f->f_head.cell_h + S(f, 10), lw, f->k >= 1.5f ? 2 : 1, col(232, 196, 120, 180));
}
static void footer(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t h = c->h, y = h - S(f, 48) + (S(f, 48) - f->f_small.cell_h) / 2, x = S(f, 40);
    const char *hints;
    if (f->phase == FGO_FRONTEND_STARTING) hints = f->game_main == 2 ? "" : f->pad_input ? "B  Cancel" : "Esc  Cancel";
    else if (f->dialog) hints = f->pad_input ? "D-pad  Choose      A  Confirm      B  Cancel" : "Arrows  Choose      Enter  Confirm      Esc  Cancel";
    else if (f->screen == SCR_CREATE && f->cr_step == CR_NAME)
        hints = f->pad_input ? "D-pad  Key      A  Type      X  Erase      Y  Page      LB/RB  Move      B  Back"
                             : "Type the name      Left/Right  Move      Backspace  Erase      Down  On-screen keys      Enter  Next      Esc  Back";
    else if (f->screen == SCR_CREATE) hints = f->pad_input ? "D-pad  Choose      A  Confirm      B  Back" : "Arrows  Choose      Enter  Confirm      Esc  Back";
    else if (f->screen == SCR_LOAD) hints = f->pad_input ? "D-pad  Select      A  Confirm      X  Delete      B  Back      Start  Settings"
                                                         : "Up/Down  Select      Left/Right  Button      Enter  Confirm      Del  Delete      Esc  Back      F1  Settings";
    else hints = f->pad_input ? "D-pad  Select      A  Confirm      B  Back      Start  Settings" : "Up/Down  Select      Enter  Confirm      Esc  Back      F1  Settings";
    fgo_ui_text(c, &f->f_small, x, y, hints, DIM);
    char status[160];
    snprintf(status, sizeof status, "%s   %s", f->attract_seen ? "Game ready" : "Loading the game data\xe2\x80\xa6", f->platform);
    const int32_t sw = fgo_ui_text_width(&f->f_small, status);
    fgo_ui_text(c, &f->f_small, c->w - x - sw, y, status, f->attract_seen ? col(150, 220, 160, 255) : GOLD);
}
static void draw_main(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t x = S(f, 72), w = (int32_t)fminf((float)c->w * 0.34f, 440.0f * f->k), h = S(f, 46), gap = S(f, 10);
    int32_t y = (int32_t)((float)c->h * 0.36f);
    for (int i = 0; i < M_COUNT; ++i) {
        char detail[200] = "";
        int32_t bh = h;
        if (i == M_CONTINUE) {
            if (f->continue_slot >= 0) { const fgo_profile_info *s = &f->slots[f->continue_slot]; char name[96], played[32];
                slot_name(s, name, sizeof name); date_text(s->last_played_unix ? s->last_played_unix : s->created_unix, played, sizeof played);
                if (s->state == FGO_PROFILE_REGISTERED) snprintf(detail, sizeof detail, "%s  \xc2\xb7  %u card%s  \xc2\xb7  %s", name, s->card_count, s->card_count == 1 ? "" : "s", played);
                else snprintf(detail, sizeof detail, "%s  \xc2\xb7  registration not finished", name); }
            else snprintf(detail, sizeof detail, "No saved Master yet");
            bh = S(f, 62);
        }
        button(f, c, x, y, w, bh, main_names[i], detail, i == f->main_focus && !f->dialog, main_enabled(f, i), HIT_MAIN, i);
        y += bh + gap;
    }
}
static void draw_load(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t x = S(f, 72), w = (int32_t)fminf((float)c->w * 0.62f, 820.0f * f->k), rh = S(f, 58), gap = S(f, 6);
    int32_t y = (int32_t)((float)c->h * 0.30f);
    fgo_ui_text_shadow(c, &f->f_head, x, y, "Select a Master", GOLD);
    y += f->f_head.cell_h + S(f, 12);
    const int32_t bottom = c->h - S(f, 48) - S(f, 70);
    const int rows = (int)f->slot_count + 1, visible = (int)((bottom - y) / (rh + gap)) > 1 ? (int)((bottom - y) / (rh + gap)) : 1;
    if (f->slot_focus < f->slot_scroll) f->slot_scroll = f->slot_focus;
    if (f->slot_focus >= f->slot_scroll + visible) f->slot_scroll = f->slot_focus - visible + 1;
    for (int i = f->slot_scroll; i < rows && i < f->slot_scroll + visible; ++i) {
        char name[160], detail[300];
        if (i == (int)f->slot_count) { snprintf(name, sizeof name, "+  Create a new Master"); snprintf(detail, sizeof detail, "A new save; the game's own registration follows"); }
        else { const fgo_profile_info *s = &f->slots[i]; slot_name(s, name, sizeof name); slot_detail(s, detail, sizeof detail);
            if (s->in_use) { size_t n = strlen(name); snprintf(name + n, sizeof name - n, "   (in use)"); } }
        /* every row is selectable: an unplayable one explains itself when chosen */
        button(f, c, x, y, w, rh, name, detail, i == f->slot_focus && !f->dialog, 1, HIT_SLOT, i);
        y += rh + gap;
    }
    if (rows > visible) { char more[64]; snprintf(more, sizeof more, "%d of %d", f->slot_focus + 1, rows); fgo_ui_text(c, &f->f_small, x + w + S(f, 12), (int32_t)((float)c->h * 0.30f) + f->f_head.cell_h + S(f, 14), more, DIM); }
    const int32_t bw = S(f, 150), bh = S(f, 42), by = bottom + S(f, 18);
    for (int b = 0; b < LB_COUNT; ++b) {
        const int enabled = b != LB_DELETE || (f->slot_focus < (int)f->slot_count && !f->slots[f->slot_focus].in_use);
        button(f, c, x + b * (bw + S(f, 12)), by, bw, bh, load_button_names[b], NULL, b == f->load_button && !f->dialog, enabled, HIT_LOAD_BUTTON, b);
    }
}
static void draw_about(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t x = S(f, 72), w = (int32_t)fminf((float)c->w * 0.6f, 860.0f * f->k);
    int32_t y = (int32_t)((float)c->h * 0.30f);
    fgo_ui_text_shadow(c, &f->f_head, x, y, "About", GOLD);
    y += f->f_head.cell_h + S(f, 14);
    char paragraph[3][600]; char where[700];
    snprintf(paragraph[0], sizeof paragraph[0], "Project Chaldea is an unofficial fan project. This build runs the original arcade game's own code through the "
             "PORTABLE runtime: its battles, Servants, story and progression are the original's.");
    snprintf(paragraph[1], sizeof paragraph[1], "No card reader, coin, credit or card printer is used. Masters are local saves on this computer; cards are issued "
             "digitally to the Master's collection.");
    snprintf(where, sizeof where, "Saves: %s", f->root[0] ? f->root : "(none)");
    snprintf(paragraph[2], sizeof paragraph[2], "Platform: %s.  Build: %s.  Interface text: GNU Unifont 15.1.05 (SIL Open Font License 1.1).", f->platform, f->build);
    const char *texts[4] = {paragraph[0], paragraph[1], where, paragraph[2]};
    for (int p = 0; p < 4; ++p) { char lines[8][200]; const int n = wrap(&f->f_body, texts[p], w, lines, 8);
        for (int i = 0; i < n; ++i) { fgo_ui_text(c, &f->f_body, x, y, lines[i], p == 2 ? DIM : TEXT); y += f->f_body.cell_h + S(f, 4); }
        y += S(f, 10); }
    button(f, c, x, y + S(f, 10), S(f, 150), S(f, 42), "Back", NULL, 1, 1, HIT_BACK, 0);
}
/* ---------------------------------------------------------------- Master creation */
static void draw_steps(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y) {
    fgo_ui_text_shadow(c, &f->f_head, x, y, "New Master", GOLD);
    int32_t sx = x + fgo_ui_text_width(&f->f_head, "New Master") + S(f, 28);
    const int32_t sy = y + (f->f_head.cell_h - f->f_small.cell_h) / 2;
    for (int i = CR_SLOT; i <= CR_CONFIRM; ++i) {
        char t[64]; snprintf(t, sizeof t, "%d  %s", i + 1, step_titles[i]);
        const uint32_t tc = i == f->cr_step ? GOLD : i < f->cr_step ? TEXT : DIM;
        fgo_ui_text(c, &f->f_small, sx, sy, t, tc);
        sx += fgo_ui_text_width(&f->f_small, t) + S(f, 22);
    }
}
static void draw_create_slot(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y, int32_t w) {
    const int32_t rh = S(f, 54), gap = S(f, 6), bottom = c->h - S(f, 48) - S(f, 20);
    fgo_ui_text(c, &f->f_body, x, y, "Choose where the new Master is saved.", TEXT); y += f->f_body.cell_h + S(f, 12);
    const int rows = (int)f->slot_count + 1, visible = (int)((bottom - y) / (rh + gap)) > 1 ? (int)((bottom - y) / (rh + gap)) : 1;
    int first = f->cr_slot_focus - visible + 1; if (first < 0) first = 0;
    for (int i = first; i < rows && i < first + visible; ++i) {
        char name[200], detail[300];
        int ok = 1;
        if (i == (int)f->slot_count) { snprintf(name, sizeof name, "+  New save slot"); snprintf(detail, sizeof detail, "A new save on this computer"); }
        else { const fgo_profile_info *s = &f->slots[i]; char n[96]; slot_name(s, n, sizeof n); ok = slot_creatable(s);
            if (ok) { snprintf(name, sizeof name, "Empty save  \xc2\xb7  %s", s->id); snprintf(detail, sizeof detail, "No Master yet: the new Master is saved here"); }
            else { snprintf(name, sizeof name, "%s  (occupied)", n); slot_detail(s, detail, sizeof detail); } }
        button(f, c, x, y, w, rh, name, detail, i == f->cr_slot_focus && !f->dialog, ok, HIT_CREATE_SLOT, i);
        if (!ok) add_hit(f, x, y, w, rh, HIT_CREATE_SLOT, i);   /* chosen: explains why it cannot be used */
        y += rh + gap;
    }
}
static void draw_create_name(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y, int32_t w) {
    char name[FGO_MASTER_NAME_UTF8_BYTES], before[FGO_MASTER_NAME_UTF8_BYTES], count[32];
    fgo_name_utf8(&f->cr_name, name, sizeof name); fgo_name_utf8_prefix(&f->cr_name, f->cr_name.cursor, before, sizeof before);
    /* the field */
    const int32_t fh = f->f_head.cell_h + S(f, 20), fw = (int32_t)fminf((float)w, 620.0f * f->k);
    fgo_ui_fill_round(c, x, y, fw, fh, 8 * f->k, col(10, 12, 26, 236));
    fgo_ui_frame_round(c, x, y, fw, fh, 8 * f->k, fmaxf(1.0f, (f->cr_field ? 2.0f : 1.2f) * f->k), f->cr_field ? GOLD : col(232, 196, 120, 110));
    add_hit(f, x, y, fw, fh, HIT_FIELD, 0);
    const int32_t tx = x + S(f, 14), ty = y + (fh - f->f_head.cell_h) / 2;
    if (name[0]) fgo_ui_text(c, &f->f_head, tx, ty, name, TEXT);
    else fgo_ui_text(c, &f->f_body, tx, y + (fh - f->f_body.cell_h) / 2, "Your Master's name", col(110, 114, 130, 255));
    if (f->cr_field) fgo_ui_fill_rect(c, tx + fgo_ui_text_width(&f->f_head, before), ty, f->k >= 1.5f ? 3 : 2, f->f_head.cell_h, GOLD);
    snprintf(count, sizeof count, "%u / %d", f->cr_name.len, FGO_MASTER_NAME_MAX_CHARS);
    fgo_ui_text(c, &f->f_small, x + fw + S(f, 12), y + (fh - f->f_small.cell_h) / 2, count, DIM);
    y += fh + S(f, 8);
    if (f->cr_checking) fgo_ui_text(c, &f->f_small, x, y, "Checking the name with the game\xe2\x80\xa6", GOLD);
    else if (f->cr_problem[0]) { char fitted[300]; fgo_ui_text_fit(&f->f_small, f->cr_problem, w, fitted, sizeof fitted); fgo_ui_text(c, &f->f_small, x, y, fitted, col(255, 150, 130, 255)); }
    else fgo_ui_text(c, &f->f_small, x, y, "Up to 12 characters: kana, letters (accents included), digits, spaces and common symbols.", DIM);
    y += f->f_small.cell_h + S(f, 12);
    /* the on-screen keyboard: page tabs, the grid, the action row */
    const int rows = fgo_osk_rows(f->osk_page);
    int32_t px = x;
    for (int pg = 0; pg < FGO_OSK_PAGES; ++pg) {
        const char *pn = fgo_osk_page_name(pg); const int32_t pw = fgo_ui_text_width(&f->f_small, pn) + S(f, 20), ph = f->f_small.cell_h + S(f, 8);
        if (pg == f->osk_page) fgo_ui_fill_round(c, px, y, pw, ph, 6 * f->k, col(232, 196, 120, 60));
        fgo_ui_text(c, &f->f_small, px + S(f, 10), y + S(f, 4), pn, pg == f->osk_page ? GOLD : DIM);
        px += pw + S(f, 6);
    }
    y += f->f_small.cell_h + S(f, 14);
    const int32_t avail = c->h - S(f, 48) - S(f, 14) - y;
    int32_t cell = (int32_t)fminf((float)w / FGO_OSK_COLUMNS, (float)avail / (float)(FGO_OSK_MAX_ROWS + 1.4f));
    if (cell > S(f, 46)) cell = S(f, 46);
    const int32_t kw = cell - S(f, 4);
    for (int r = 0; r < rows; ++r) for (int k = 0; k < FGO_OSK_COLUMNS; ++k) {
        const uint32_t cp = fgo_osk_cell(f->osk_page, r, k); if (!cp) continue;
        const int32_t kx = x + k * cell, ky = y + r * cell; const int focused = !f->cr_field && f->osk_row == r && f->osk_col == k;
        char t[5] = {0}; fgo_utf8_put(cp, t);
        fgo_ui_fill_round(c, kx, ky, kw, kw, 6 * f->k, focused ? col(214, 172, 92, 245) : col(18, 22, 40, 210));
        if (!focused) fgo_ui_frame_round(c, kx, ky, kw, kw, 6 * f->k, fmaxf(1.0f, f->k), col(232, 196, 120, 70));
        fgo_ui_text(c, &f->f_body, kx + (kw - fgo_ui_text_width(&f->f_body, t)) / 2, ky + (kw - f->f_body.cell_h) / 2, t, focused ? col(24, 18, 10, 255) : TEXT);
        add_hit(f, kx, ky, kw, kw, HIT_OSK_KEY, r * FGO_OSK_COLUMNS + k);
    }
    /* the action row is at least as wide as the name field, so its labels fit at every size */
    const int32_t row_w = (int32_t)fmaxf((float)(FGO_OSK_COLUMNS * cell), (float)fw);
    const int32_t ay = y + rows * cell + S(f, 6), aw = (row_w - (OSK_ACTIONS - 1) * S(f, 8)) / OSK_ACTIONS, ah = S(f, 40);
    for (int a = 0; a < OSK_ACTIONS; ++a) {
        char label[64]; if (a == OSK_PAGE) snprintf(label, sizeof label, "Page: %s", fgo_osk_page_name((f->osk_page + 1) % FGO_OSK_PAGES)); else snprintf(label, sizeof label, "%s", osk_action_names[a]);
        button(f, c, x + a * (aw + S(f, 8)), ay, aw, ah, label, NULL, !f->cr_field && f->osk_row == rows && f->osk_col == a, 1, HIT_OSK_ACTION, a);
    }
}
static void draw_create_look(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y, int32_t w) {
    fgo_ui_text(c, &f->f_body, x, y, "Choose your Master's appearance. It is the game's own choice of two Masters.", TEXT);
    y += f->f_body.cell_h + S(f, 18);
    const int32_t bw = (int32_t)fminf((float)(w - S(f, 16)) / 2.0f, 300.0f * f->k), bh = S(f, 120);
    for (int i = 0; i < 2; ++i) {
        const int32_t bx = x + i * (bw + S(f, 16));
        button(f, c, bx, y, bw, bh, look_names[i], i == FGO_MASTER_LOOK_MALE ? "Male Master" : "Female Master", f->cr_look == i && f->cr_button == 0 && !f->dialog, 1, HIT_LOOK, i);
        if (f->cr_look == i) fgo_ui_frame_round(c, bx - S(f, 3), y - S(f, 3), bw + S(f, 6), bh + S(f, 6), 10 * f->k, fmaxf(1.0f, 2.0f * f->k), GOLD);
    }
    button(f, c, x, y + bh + S(f, 24), S(f, 150), S(f, 42), "Back", NULL, f->cr_button == 2 && !f->dialog, 1, HIT_CREATE_BUTTON, 2);
}
static void draw_create_confirm(fgo_frontend *f, fgo_ui_canvas *c, int32_t x, int32_t y, int32_t w) {
    char name[FGO_MASTER_NAME_UTF8_BYTES], line[300];
    fgo_name_utf8(&f->cr_name, name, sizeof name);
    const char *slot = f->cr_slot >= 0 && f->cr_slot < (int)f->slot_count ? f->slots[f->cr_slot].id : "a new save slot";
    const int32_t pad = S(f, 20), lh = f->f_body.cell_h + S(f, 8), ph = pad * 2 + 3 * lh, pw = (int32_t)fminf((float)w, 620.0f * f->k);
    fgo_ui_fill_round(c, x, y, pw, ph, 10 * f->k, col(12, 14, 28, 236));
    fgo_ui_frame_round(c, x, y, pw, ph, 10 * f->k, fmaxf(1.0f, 1.5f * f->k), col(232, 196, 120, 200));
    const char *labels[3] = {"Name", "Appearance", "Save"}; const char *values[3] = {name, look_names[f->cr_look & 1], slot};
    for (int i = 0; i < 3; ++i) {
        fgo_ui_text(c, &f->f_body, x + pad, y + pad + i * lh, labels[i], DIM);
        fgo_ui_text(c, &f->f_body, x + pad + S(f, 150), y + pad + i * lh, values[i], i == 0 ? GOLD : TEXT);
    }
    y += ph + S(f, 16);
    snprintf(line, sizeof line, "Your Master is saved only on this computer. No card, account, online service or payment is used, so the "
             "arcade's card-service terms window is not shown. The game's first summon and battle tutorial follow.");
    char lines[6][200]; const int n = wrap(&f->f_small, line, pw, lines, 6);
    for (int i = 0; i < n; ++i) { fgo_ui_text(c, &f->f_small, x, y, lines[i], DIM); y += f->f_small.cell_h + S(f, 3); }
    y += S(f, 16);
    button(f, c, x, y, S(f, 220), S(f, 44), "Create and start", NULL, f->cr_button == 0 && !f->dialog, 1, HIT_CREATE_BUTTON, 0);
    button(f, c, x + S(f, 232), y, S(f, 150), S(f, 44), "Back", NULL, f->cr_button == 1 && !f->dialog, 1, HIT_CREATE_BUTTON, 1);
}
static void draw_create(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t x = S(f, 72), w = (int32_t)fminf((float)c->w - 2.0f * (float)x, 820.0f * f->k);
    int32_t y = (int32_t)((float)c->h * 0.24f);
    draw_steps(f, c, x, y);
    y += f->f_head.cell_h + S(f, 16);
    switch (f->cr_step) {
    case CR_SLOT: draw_create_slot(f, c, x, y, w); break;
    case CR_NAME: draw_create_name(f, c, x, y, w); break;
    case CR_LOOK: draw_create_look(f, c, x, y, w); break;
    case CR_CONFIRM: draw_create_confirm(f, c, x, y, w); break;
    }
}
static void draw_dialog(fgo_frontend *f, fgo_ui_canvas *c) {
    fgo_ui_fill_rect(c, 0, 0, c->w, c->h, col(0, 0, 0, 120));
    const int32_t w = (int32_t)fminf((float)c->w * 0.7f, 680.0f * f->k), pad = S(f, 24);
    char lines[10][200]; const int n = wrap(&f->f_body, f->dialog_body, w - 2 * pad, lines, 10);
    const int32_t bh = S(f, 42), h = pad + f->f_head.cell_h + S(f, 14) + n * (f->f_body.cell_h + S(f, 4)) + S(f, 18) + bh + pad;
    const int32_t x = (c->w - w) / 2, y = (c->h - h) / 2;
    fgo_ui_fill_round(c, x, y, w, h, 12 * f->k, col(12, 14, 28, 246));
    fgo_ui_frame_round(c, x, y, w, h, 12 * f->k, fmaxf(1.0f, 1.5f * f->k), col(232, 196, 120, 210));
    int32_t ty = y + pad;
    fgo_ui_text(c, &f->f_head, x + pad, ty, f->dialog_title, GOLD); ty += f->f_head.cell_h + S(f, 14);
    for (int i = 0; i < n; ++i) { fgo_ui_text(c, &f->f_body, x + pad, ty, lines[i], TEXT); ty += f->f_body.cell_h + S(f, 4); }
    const char *labels[2];
    switch (f->dialog) {
    case DLG_NEW: labels[0] = "Create"; labels[1] = "Cancel"; break;
    case DLG_DELETE: labels[0] = "Delete"; labels[1] = "Cancel"; break;
    case DLG_EXIT: labels[0] = "Exit"; labels[1] = "Cancel"; break;
    default: labels[0] = "OK"; labels[1] = NULL; break;
    }
    /* left to right: the action, then Cancel */
    const int count = labels[1] ? 2 : 1; const int32_t bw = S(f, 150), gap = S(f, 12), by = y + h - pad - bh;
    int32_t bx = x + w - pad - count * bw - (count - 1) * gap;
    for (int b = 0; b < count; ++b, bx += bw + gap) button(f, c, bx, by, bw, bh, labels[b], NULL, b == f->dialog_focus, 1, HIT_DIALOG, b);
}
/* what the game does while a session starts: a step of five */
static int starting_step(const fgo_frontend *f) {
    if (!f->attract_seen) return 1;
    if (f->game_main != 2) return 2;
    const uint32_t s = f->selector ? f->selector - 1 : 0;
    return s < 2 ? 3 : s < 8 ? 4 : 5;
}
static const char *starting_text(const fgo_frontend *f) {
    static const char *const text[] = {"Loading the game's data\xe2\x80\xa6", "Opening your save\xe2\x80\xa6", "Reading your Master\xe2\x80\xa6", "Checking your Master\xe2\x80\xa6", "Entering Chaldea\xe2\x80\xa6"};
    return text[starting_step(f) - 1];
}
#define STARTING_NOTE "Your Master's save opens by itself. If a voice asks for a card, there is nothing to do."
void fgo_frontend_progress(fgo_frontend *f, uint32_t selector_state) {
    if (!f) return;
    const uint32_t s = selector_state == FGO_FRONTEND_NO_STATE ? 0 : selector_state + 1;
    if (f->selector != s) { f->selector = s; f->dirty = 1; }
}
static void draw_starting(fgo_frontend *f, fgo_ui_canvas *c) {
    const int32_t bw = S(f, 150), bh = S(f, 40);
    const int32_t w = (int32_t)fminf((float)c->w * 0.6f, 600.0f * f->k), pad = S(f, 24), h = pad * 2 + f->f_head.cell_h + S(f, 14) + 2 * (f->f_body.cell_h + S(f, 4)) + S(f, 14) + bh;
    const int32_t x = (c->w - w) / 2, y = (c->h - h) / 2;
    fgo_ui_fill_round(c, x, y, w, h, 12 * f->k, col(12, 14, 28, 240));
    fgo_ui_frame_round(c, x, y, w, h, 12 * f->k, fmaxf(1.0f, 1.5f * f->k), col(232, 196, 120, 210));
    char head[200], fitted[200]; snprintf(head, sizeof head, "Starting  \xe2\x80\x94  %s", f->playing_name);
    fgo_ui_text_fit(&f->f_head, head, w - 2 * pad, fitted, sizeof fitted);
    fgo_ui_text(c, &f->f_head, x + pad, y + pad, fitted, GOLD);
    fgo_ui_text(c, &f->f_body, x + pad, y + pad + f->f_head.cell_h + S(f, 14), starting_text(f), TEXT);
    fgo_ui_text(c, &f->f_small, x + pad, y + pad + f->f_head.cell_h + S(f, 14) + f->f_body.cell_h + S(f, 8), STARTING_NOTE, DIM);
    button(f, c, x + w - pad - bw, y + h - pad - bh, bw, bh, "Cancel", NULL, 0, f->game_main != 2, HIT_CANCEL_START, 0);
}
/* ================================================================ loading screen (fgo_frontend_loading) */
/* The seal drawn by the launcher (apps/launcher-qt/qml/Emblem.qml), here with the canvas primitives. D = its diameter. */
static void emblem(fgo_ui_canvas *c, float cx, float cy, float D, float k) {
    const float PI2 = 6.2831853f;
    fgo_ui_glow(c, cx, cy, D * 0.50f, col(159, 208, 255, 56));
    fgo_ui_ring(c, cx, cy, D * 0.485f, fmaxf(1.0f, 1.6f * k), col(217, 183, 106, 150));
    fgo_ui_ring(c, cx, cy, D * 0.425f, fmaxf(1.0f, 1.0f * k), col(159, 208, 255, 75));
    for (int i = 0; i < 120; ++i) {
        const float a = (float)i / 120.0f * PI2; const int lg = i % 5 == 0;
        const float r0 = D * (lg ? 0.440f : 0.452f), r1 = D * 0.472f;
        fgo_ui_line(c, cx + cosf(a) * r0, cy + sinf(a) * r0, cx + cosf(a) * r1, cy + sinf(a) * r1, fmaxf(1.0f, (lg ? 1.6f : 1.0f) * k),
                    lg ? col(217, 183, 106, 190) : col(217, 183, 106, 97));
    }
    fgo_ui_ring(c, cx, cy, D * 0.355f, fmaxf(1.0f, 1.2f * k), col(159, 208, 255, 97));
    fgo_ui_ring(c, cx, cy, D * 0.300f, fmaxf(1.0f, 1.0f * k), col(217, 183, 106, 115));
    for (int i = 0; i < 12; ++i) {
        const float a = (float)i / 12.0f * PI2;
        fgo_ui_disc(c, cx + cosf(a) * D * 0.355f, cy + sinf(a) * D * 0.355f, fmaxf(1.5f, D * 0.011f), col(217, 183, 106, 217));
    }
    for (int t = 0; t < 2; ++t) {
        const float s = t ? -1.0f : 1.0f;
        for (int j = 0; j < 3; ++j) {
            const float a = -1.5707963f + (float)j * PI2 / 3.0f, b = -1.5707963f + (float)((j + 1) % 3) * PI2 / 3.0f;
            fgo_ui_line(c, cx + cosf(a) * D * 0.300f * s, cy + sinf(a) * D * 0.300f * s, cx + cosf(b) * D * 0.300f * s, cy + sinf(b) * D * 0.300f * s,
                        fmaxf(1.0f, 1.3f * k), col(159, 208, 255, 128));
        }
    }
    fgo_ui_ring(c, cx, cy, D * 0.150f, fmaxf(1.0f, 1.4f * k), col(217, 183, 106, 178));
    fgo_ui_ring(c, cx, cy, D * 0.115f, fmaxf(1.0f, 1.0f * k), col(159, 208, 255, 115));
    fgo_ui_glow(c, cx, cy, D * 0.10f, col(242, 245, 251, 235));
}
/* the bar's place (shared by the full layer's captions and the bar layer) */
static void bar_rect(const fgo_frontend *f, int32_t *x, int32_t *y, int32_t *w, int32_t *h) {
    *x = S(f, 72); *w = (int32_t)fminf((float)f->vw * 0.40f, 520.0f * f->k); *h = S(f, 10); *y = (int32_t)((float)f->vh * 0.62f);
}
static int load_step(const fgo_frontend *f) { return f->attract_seen ? 3 : 2; }   /* the active segment, 0-based */
static const char *load_caption(const fgo_frontend *f) { return load_step(f) == 2 ? "Loading the game data" : "Opening the main menu"; }
static void draw_loading(fgo_frontend *f) {
    const size_t need = (size_t)f->vw * f->vh;
    if (need > f->cap) { uint32_t *p = (uint32_t *)realloc(f->px, need * 4); if (!p) return; f->px = p; f->cap = need; }
    fgo_ui_canvas c = {f->px, (int32_t)f->vw, (int32_t)f->vh, (int32_t)f->vw};
    const int32_t w = c.w, h = c.h;
    /* night sky: three stops, drawn two rows at a time */
    for (int32_t y = 0; y < h; y += 2) {
        const float t = (float)y / (float)h;
        const float u = t < 0.55f ? t / 0.55f : (t - 0.55f) / 0.45f;
        const uint32_t r = t < 0.55f ? (uint32_t)(11.0f + (6.0f - 11.0f) * u) : (uint32_t)(6.0f + (3.0f - 6.0f) * u);
        const uint32_t g = t < 0.55f ? (uint32_t)(21.0f + (10.0f - 21.0f) * u) : (uint32_t)(10.0f + (6.0f - 10.0f) * u);
        const uint32_t b = t < 0.55f ? (uint32_t)(48.0f + (20.0f - 48.0f) * u) : (uint32_t)(20.0f + (12.0f - 20.0f) * u);
        const uint32_t px = col(r, g, b, 255);
        for (int32_t j = 0; j < 2 && y + j < h; ++j) { uint32_t *row = c.px + (size_t)(y + j) * (size_t)c.stride; for (int32_t x = 0; x < w; ++x) row[x] = px; }
    }
    fgo_ui_fill_rect(&c, 0, (int32_t)((float)h * 0.74f), w, 1, col(217, 183, 106, 26));
    const float D = fminf((float)h * 0.88f, (float)w * 0.52f);
    emblem(&c, (float)w * 0.70f, (float)h * 0.50f, D, f->k);
    const int32_t x = S(f, 72);
    title(f, &c, x, (int32_t)((float)h * 0.30f));
    int32_t bx, by, bw, bh; bar_rect(f, &bx, &by, &bw, &bh);
    char step[32]; snprintf(step, sizeof step, "Step %d of 4", load_step(f) + 1);
    const int32_t ty = by + bh + S(f, 18);
    fgo_ui_text(&c, &f->f_body, bx, ty, load_caption(f), TEXT);
    fgo_ui_text(&c, &f->f_small, bx + bw - fgo_ui_text_width(&f->f_small, step), ty + (f->f_body.cell_h - f->f_small.cell_h) / 2, step, DIM);
    char foot[200]; snprintf(foot, sizeof foot, "%s   %s", f->platform, f->build);
    fgo_ui_text(&c, &f->f_small, S(f, 40), h - S(f, 36), foot, col(111, 128, 163, 255));
    ++f->version;
}
/* the bar: four segments; the active one shimmers (the process is alive), and the data segment fills with the task state */
static void draw_bar(fgo_frontend *f, uint64_t now) {
    int32_t bx, by, bw, bh; bar_rect(f, &bx, &by, &bw, &bh);
    const int32_t m = S(f, 6), lw = bw + 2 * m, lh = bh + 2 * m;
    if ((size_t)lw * lh > f->bar_cap) { uint32_t *p = (uint32_t *)realloc(f->bar_px, (size_t)lw * lh * 4); if (!p) return; f->bar_px = p; f->bar_cap = (size_t)lw * lh; }
    fgo_ui_canvas c = {f->bar_px, lw, lh, lw};
    fgo_ui_clear(&c, 0);
    const int32_t gap = S(f, 6), sw = (bw - 3 * gap) / 4;
    const int active = load_step(f);
    float frac[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    frac[2] = f->attract_seen ? 1.0f : f->load_state == FGO_FRONTEND_NO_STATE ? 0.0f : (float)f->load_state / 12.0f;
    const float phase = (float)((now / 1000000ull) % 1700ull) / 1700.0f;
    for (int i = 0; i < 4; ++i) {
        const int32_t sx = m + i * (sw + gap);
        fgo_ui_fill_round(&c, sx, m, sw, bh, (float)bh * 0.5f, col(159, 208, 255, 30));
        const int32_t fw = (int32_t)((float)sw * frac[i] + 0.5f);
        if (fw > 0) fgo_ui_fill_round(&c, sx, m, fw < bh ? bh : fw, bh, (float)bh * 0.5f, col(217, 183, 106, 235));
        if (i == active) {   /* a soft highlight sweeps along the segment */
            const float centre = (float)sx + (phase * 1.5f - 0.25f) * (float)sw, spread = (float)sw * 0.22f;
            for (int32_t px = 0; px < sw; ++px) {
                const float d = ((float)(sx + px) - centre) / spread, a = expf(-d * d);
                if (a > 0.02f) fgo_ui_fill_rect(&c, sx + px, m, 1, bh, col(242, 245, 251, (uint32_t)(a * 120.0f)));
            }
        }
    }
    ++f->bar_version;
}
void fgo_frontend_loading(fgo_frontend *f, int active, uint32_t task_state) {
    if (!f) return;
    if (task_state != FGO_FRONTEND_NO_STATE) {
        if (task_state > 12) task_state = 12;
        if (f->load_state == FGO_FRONTEND_NO_STATE || task_state > f->load_state) f->load_state = task_state;   /* never backwards */
    }
    if ((active != 0) != f->loading) { f->loading = active != 0; f->dirty = 1; f->load_sig = UINT32_MAX; }
}
int fgo_frontend_is_loading(const fgo_frontend *f) { return f && f->loading; }
int fgo_frontend_game_started(const fgo_frontend *f) { return f && f->attract_seen; }
void fgo_frontend_present_bar(fgo_frontend *f, uint64_t now, uint32_t vw, uint32_t vh, fgo_overlay_layer *layer) {
    if (!layer) return;
    memset(layer, 0, sizeof *layer);
    if (!f || !f->loading || !fgo_frontend_visible(f) || !vw || !vh || vw != f->vw || vh != f->vh || !f->px) return;
    draw_bar(f, now);
    int32_t bx, by, bw, bh; bar_rect(f, &bx, &by, &bw, &bh);
    const int32_t m = S(f, 6);
    layer->x = bx - m; layer->y = by - m; layer->w = (uint32_t)(bw + 2 * m); layer->h = (uint32_t)(bh + 2 * m); layer->pixels = f->bar_px; layer->version = f->bar_version;
}

static void draw(fgo_frontend *f) {
    const size_t need = (size_t)f->vw * f->vh;
    if (need > f->cap) { uint32_t *p = (uint32_t *)realloc(f->px, need * 4); if (!p) return; f->px = p; f->cap = need; }
    fgo_ui_canvas c = {f->px, (int32_t)f->vw, (int32_t)f->vh, (int32_t)f->vw};
    fgo_ui_clear(&c, 0);
    f->hit_count = 0;
    backdrop(f, &c);
    if (f->screen != SCR_CREATE || f->phase != FGO_FRONTEND_MENU) title(f, &c, S(f, 72), (int32_t)((float)f->vh * 0.10f));
    else fgo_ui_text_shadow(&c, &f->f_head, S(f, 72), (int32_t)((float)f->vh * 0.10f), "FATE/GRAND ORDER ARCADE", TEXT);
    if (f->phase == FGO_FRONTEND_STARTING) { draw_main(f, &c); f->hit_count = 0; fgo_ui_fill_rect(&c, 0, 0, c.w, c.h, col(0, 0, 0, 110)); draw_starting(f, &c); }
    else {
        if (f->screen == SCR_LOAD) draw_load(f, &c); else if (f->screen == SCR_ABOUT) draw_about(f, &c);
        else if (f->screen == SCR_CREATE) draw_create(f, &c); else draw_main(f, &c);
        if (f->dialog) { f->hit_count = 0; draw_dialog(f, &c); }
    }
    if (f->notice[0] && f->now < f->notice_until) {
        const int32_t pad = S(f, 12), tw = fgo_ui_text_width(&f->f_body, f->notice), w = tw + 2 * pad, h = f->f_body.cell_h + 2 * pad;
        const int32_t x = (c.w - w) / 2, y = S(f, 24);
        fgo_ui_fill_round(&c, x, y, w, h, 8 * f->k, col(20, 24, 44, 236));
        fgo_ui_frame_round(&c, x, y, w, h, 8 * f->k, fmaxf(1.0f, 1.2f * f->k), col(232, 196, 120, 200));
        fgo_ui_text(&c, &f->f_body, x + pad, y + pad, f->notice, TEXT);
    }
    footer(f, &c);
    ++f->version; ++f->counters.redraws;
}
static int fonts(fgo_frontend *f) {
    return fgo_ui_font_scale(&f->f_title, fmaxf(0.75f, 2.5f * f->k)) && fgo_ui_font_scale(&f->f_head, fmaxf(0.75f, 1.55f * f->k)) &&
           fgo_ui_font_scale(&f->f_body, fmaxf(0.75f, 1.2f * f->k)) && fgo_ui_font_scale(&f->f_small, fmaxf(0.75f, 0.95f * f->k));
}
/* ================================================================ the screens as data (pc_frontend.h fgo_frontend_view) */
_Static_assert(OSK_ACTIONS == 4, "fgo_frontend_view.osk_action holds the four keyboard actions");
static void view_button(fgo_frontend_view_button *b, const char *label, int kind, int enabled, int focused) {
    snprintf(b->label, sizeof b->label, "%s", label); b->kind = (uint8_t)kind; b->enabled = (uint8_t)(enabled != 0); b->focused = (uint8_t)(focused != 0);
}
static void view_row(fgo_frontend_view *v, const char *label, const char *detail, int enabled, int focused, int selected) {
    if (v->rows >= FGO_VIEW_ROWS) return;
    fgo_frontend_view_row *r = &v->row[v->rows++];
    snprintf(r->label, sizeof r->label, "%s", label); snprintf(r->detail, sizeof r->detail, "%s", detail ? detail : "");
    r->enabled = (uint8_t)(enabled != 0); r->focused = (uint8_t)(focused != 0); r->selected = (uint8_t)(selected != 0);
}
/* the list window: `visible` rows around the focused one */
static int view_first(int focus, int total, int visible) {
    int first = focus - visible + 1; if (first < 0) first = 0;
    if (first > total - visible) first = total - visible > 0 ? total - visible : 0;
    return first;
}
static const char *view_hints(const fgo_frontend *f) {
    if (f->phase == FGO_FRONTEND_STARTING) return f->game_main == 2 ? "" : f->pad_input ? "B  Cancel" : "Esc  Cancel";
    if (f->dialog) return f->pad_input ? "D-pad  Choose      A  Confirm      B  Cancel" : "Arrows  Choose      Enter  Confirm      Esc  Cancel";
    if (f->screen == SCR_CREATE) return f->pad_input ? "D-pad  Choose      A  Confirm      B  Back" : "Arrows  Choose      Enter  Confirm      Esc  Back";
    const int settings = f->desc.host.open_settings != NULL;
    if (f->screen == SCR_LOAD) return f->pad_input ? (settings ? "D-pad  Select      A  Confirm      X  Delete      B  Back      Start  Settings" : "D-pad  Select      A  Confirm      X  Delete      B  Back")
                                                   : (settings ? "Up/Down  Select      Left/Right  Button      Enter  Confirm      Del  Delete      Esc  Back      F1  Settings"
                                                               : "Up/Down  Select      Left/Right  Button      Enter  Confirm      Del  Delete      Esc  Back");
    if (!settings) return f->pad_input ? "D-pad  Select      A  Confirm      B  Back" : "Up/Down  Select      Enter  Confirm      Esc  Back";
    return f->pad_input ? "D-pad  Select      A  Confirm      B  Back      Start  Settings" : "Up/Down  Select      Enter  Confirm      Esc  Back      F1  Settings";
}
void fgo_frontend_set_settings_available(fgo_frontend *f, int available) {
    if (!f || available) return;   /* only ever withdrawn: the host's callback is kept otherwise */
    f->desc.host.open_settings = NULL; f->dirty = 1;
    if (f->main_focus == M_SETTINGS && !main_enabled(f, M_SETTINGS)) f->main_focus = f->continue_slot >= 0 ? M_CONTINUE : M_NEW;
}
void fgo_frontend_get_view(const fgo_frontend *f, fgo_frontend_view *v) {
    if (!v) return;
    memset(v, 0, sizeof *v);
    if (!f || !fgo_frontend_visible(f)) return;
    v->native = 1;
    snprintf(v->hints, sizeof v->hints, "%s", view_hints(f));
    if (f->notice[0] && f->now < f->notice_until) snprintf(v->notice, sizeof v->notice, "%s", f->notice);
    if (f->phase == FGO_FRONTEND_STARTING) {
        v->screen = FGO_VIEW_STARTING; v->covered = f->hide_selector && f->game_main == 2;
        snprintf(v->title, sizeof v->title, "Starting  \xe2\x80\x94  %s", f->playing_name);
        { char bar[5 * 4 + 1] = ""; const int step = starting_step(f);
          for (int i = 0; i < 5; ++i) strcat(bar, i < step ? "\xe2\x96\xa0" : "\xe2\x96\xa1");
          snprintf(v->body, sizeof v->body, "%s\n\n%s\n\n" STARTING_NOTE, starting_text(f), bar); }
        view_button(&v->button[v->buttons++], "Cancel", FGO_VB_CANCEL, f->game_main != 2, 1);
        return;
    }
    switch (f->screen) {
    case SCR_MAIN: {
        v->screen = FGO_VIEW_MAIN; snprintf(v->title, sizeof v->title, "Project Chaldea");
        for (int i = 0; i < M_COUNT; ++i) {
            char detail[200] = "";
            if (i == M_CONTINUE) {
                if (f->continue_slot >= 0) { const fgo_profile_info *s = &f->slots[f->continue_slot]; char name[96]; slot_name(s, name, sizeof name);
                    if (s->state == FGO_PROFILE_REGISTERED) snprintf(detail, sizeof detail, "%s  \xc2\xb7  %u card%s", name, s->card_count, s->card_count == 1 ? "" : "s");
                    else snprintf(detail, sizeof detail, "%s  \xc2\xb7  registration not finished", name); }
                else snprintf(detail, sizeof detail, "No saved Master yet");
            }
            view_row(v, main_names[i], detail, main_enabled(f, i), i == f->main_focus && !f->dialog, 0);
        }
        v->total = M_COUNT; break; }
    case SCR_LOAD: {
        v->screen = FGO_VIEW_LOAD; snprintf(v->title, sizeof v->title, "Select a Master");
        const int total = (int)f->slot_count + 1, visible = 6; v->total = total; v->first = view_first(f->slot_focus, total, visible);
        for (int i = v->first; i < total && i < v->first + visible; ++i) {
            char name[160], detail[300];
            if (i == (int)f->slot_count) { snprintf(name, sizeof name, "+  Create a new Master"); snprintf(detail, sizeof detail, "A new save; the game's own registration follows"); }
            else { const fgo_profile_info *s = &f->slots[i]; slot_name(s, name, sizeof name); slot_detail(s, detail, sizeof detail);
                if (s->in_use) { size_t n = strlen(name); snprintf(name + n, sizeof name - n, "   (in use)"); } }
            view_row(v, name, detail, 1, i == f->slot_focus && !f->dialog, 0);
        }
        const int can_delete = f->slot_focus < (int)f->slot_count && !f->slots[f->slot_focus].in_use;
        view_button(&v->button[v->buttons++], "Start", FGO_VB_PLAY, 1, f->load_button == LB_PLAY && !f->dialog);
        view_button(&v->button[v->buttons++], "Delete", FGO_VB_DELETE, can_delete, f->load_button == LB_DELETE && !f->dialog);
        view_button(&v->button[v->buttons++], "Back", FGO_VB_BACK, 1, f->load_button == LB_BACK && !f->dialog);
        break; }
    case SCR_ABOUT:
        v->screen = FGO_VIEW_ABOUT; snprintf(v->title, sizeof v->title, "About");
        snprintf(v->body, sizeof v->body, "Project Chaldea is an unofficial fan project. This build runs the original arcade game's own code "
                 "through the PORTABLE runtime: its battles, Servants, story and progression are the original's.\n\nNo card reader, coin, "
                 "credit or card printer is used. Masters are local saves on this computer; cards are issued digitally to the Master's "
                 "collection.\n\nSaves: %s\nPlatform: %s.  Build: %s.", f->root[0] ? f->root : "(none)", f->platform, f->build);
        view_button(&v->button[v->buttons++], "Back", FGO_VB_BACK, 1, 1);
        break;
    case SCR_CREATE:
        v->step = f->cr_step + 1; v->steps = 4;
        snprintf(v->title, sizeof v->title, "New Master  \xc2\xb7  %d  %s", f->cr_step + 1, step_titles[f->cr_step]);
        switch (f->cr_step) {
        case CR_SLOT: {
            v->screen = FGO_VIEW_CREATE_SLOT; snprintf(v->body, sizeof v->body, "Choose where the new Master is saved.");
            const int total = (int)f->slot_count + 1, visible = 5; v->total = total; v->first = view_first(f->cr_slot_focus, total, visible);
            for (int i = v->first; i < total && i < v->first + visible; ++i) {
                char name[200], detail[300]; int ok = 1;
                if (i == (int)f->slot_count) { snprintf(name, sizeof name, "+  New save slot"); snprintf(detail, sizeof detail, "A new save on this computer"); }
                else { const fgo_profile_info *s = &f->slots[i]; char n[96]; slot_name(s, n, sizeof n); ok = slot_creatable(s);
                    if (ok) { snprintf(name, sizeof name, "Empty save  \xc2\xb7  %s", s->id); snprintf(detail, sizeof detail, "No Master yet: the new Master is saved here"); }
                    else { snprintf(name, sizeof name, "%s  (occupied)", n); slot_detail(s, detail, sizeof detail); } }
                view_row(v, name, detail, ok, i == f->cr_slot_focus && !f->dialog, 0);
            }
            break; }
        case CR_NAME:
            v->screen = FGO_VIEW_CREATE_NAME;
            fgo_name_utf8(&f->cr_name, v->name, sizeof v->name); fgo_name_utf8_prefix(&f->cr_name, f->cr_name.cursor, v->name_before, sizeof v->name_before);
            v->name_chars = (int)f->cr_name.len; v->field_focused = f->cr_field && !f->dialog; v->checking = f->cr_checking;
            if (f->cr_checking) snprintf(v->name_help, sizeof v->name_help, "Checking the name with the game\xe2\x80\xa6");
            else if (f->cr_problem[0]) { snprintf(v->name_help, sizeof v->name_help, "%s", f->cr_problem); v->problem = 1; }
            else snprintf(v->name_help, sizeof v->name_help, "Up to %d characters: kana, letters (accents included), digits, spaces and common symbols.", FGO_MASTER_NAME_MAX_CHARS);
            v->osk_page = f->osk_page; v->osk_rows = fgo_osk_rows(f->osk_page);
            v->osk_row = f->cr_field || f->dialog ? -1 : f->osk_row; v->osk_col = f->osk_col;
            for (int a = 0; a < OSK_ACTIONS; ++a) {
                if (a == OSK_PAGE) snprintf(v->osk_action[a], sizeof v->osk_action[a], "Page: %s", fgo_osk_page_name((f->osk_page + 1) % FGO_OSK_PAGES));
                else snprintf(v->osk_action[a], sizeof v->osk_action[a], "%s", osk_action_names[a]); }
            snprintf(v->hints, sizeof v->hints, "%s", f->pad_input ? "D-pad  Key      A  Type      X  Erase      Y  Page      LB/RB  Move      B  Back"
                     : "Type the name      Left/Right  Move      Backspace  Erase      Down  Keys      Enter  Next      Esc  Back");
            break;
        case CR_LOOK:
            v->screen = FGO_VIEW_CREATE_LOOK; snprintf(v->body, sizeof v->body, "Choose your Master's appearance: the game's own two Masters.");
            for (int i = 0; i < 2; ++i) view_row(v, look_names[i], i == FGO_MASTER_LOOK_MALE ? "Male Master" : "Female Master", 1,
                                                f->cr_look == i && f->cr_button == 0 && !f->dialog, f->cr_look == i);
            v->total = 2;
            view_button(&v->button[v->buttons++], "Back", FGO_VB_BACK, 1, f->cr_button == 2 && !f->dialog);
            break;
        case CR_CONFIRM: {
            v->screen = FGO_VIEW_CREATE_CONFIRM;
            char name[FGO_MASTER_NAME_UTF8_BYTES]; fgo_name_utf8(&f->cr_name, name, sizeof name);
            const char *slot = f->cr_slot >= 0 && f->cr_slot < (int)f->slot_count ? f->slots[f->cr_slot].id : "a new save slot";
            snprintf(v->body, sizeof v->body, "Name: %s\nAppearance: %s\nSave: %s\n\nYour Master is saved only on this computer. No card, account, "
                     "online service or payment is used. The game's first summon and battle tutorial follow.", name, look_names[f->cr_look & 1], slot);
            view_button(&v->button[v->buttons++], "Start", FGO_VB_CREATE, 1, f->cr_button == 0 && !f->dialog);
            view_button(&v->button[v->buttons++], "Back", FGO_VB_BACK, 1, f->cr_button == 1 && !f->dialog);
            break; }
        }
        break;
    }
    if (f->dialog) {
        v->dialog = f->dialog; snprintf(v->dialog_title, sizeof v->dialog_title, "%s", f->dialog_title); snprintf(v->dialog_body, sizeof v->dialog_body, "%s", f->dialog_body);
        switch (f->dialog) {
        case DLG_NEW: view_button(&v->dialog_button[0], "Yes", FGO_VB_CREATE, 1, f->dialog_focus == 0); view_button(&v->dialog_button[1], "Cancel", FGO_VB_CANCEL, 1, f->dialog_focus == 1); v->dialog_buttons = 2; break;
        case DLG_DELETE: view_button(&v->dialog_button[0], "Delete", FGO_VB_DELETE, 1, f->dialog_focus == 0); view_button(&v->dialog_button[1], "Cancel", FGO_VB_CANCEL, 1, f->dialog_focus == 1); v->dialog_buttons = 2; break;
        case DLG_EXIT: view_button(&v->dialog_button[0], "Yes", FGO_VB_EXIT, 1, f->dialog_focus == 0); view_button(&v->dialog_button[1], "Cancel", FGO_VB_CANCEL, 1, f->dialog_focus == 1); v->dialog_buttons = 2; break;
        default: view_button(&v->dialog_button[0], "OK", FGO_VB_OK, 1, 1); v->dialog_buttons = 1; break;
        }
    }
}
static void view_pointer_act(fgo_frontend *f, uint64_t now, int target, int index);
void fgo_frontend_view_pointer(fgo_frontend *f, uint64_t now, int target, int index) {
    if (!f || !fgo_frontend_visible(f)) return;
    const uint64_t before = focus_sig(f); const int screen = f->screen, dialog = f->dialog, step = f->cr_step; const fgo_frontend_phase phase = f->phase;
    view_pointer_act(f, now, target, index);
    /* a press on a row that only focused it is a move; any other press acted (confirm), unless it changed nothing */
    const int same_place = f->screen == screen && f->dialog == dialog && f->cr_step == step && f->phase == phase;
    if (target == 0 && same_place && focus_sig(f) != before) ui(f, FGO_UI_EVENT_MOVE);
    else if (!same_place || focus_sig(f) != before || target != 0) ui(f, FGO_UI_EVENT_CONFIRM);
}
static void view_pointer_act(fgo_frontend *f, uint64_t now, int target, int index) {
    f->now = now; f->pad_input = 0; f->dirty = 1;
    if (f->phase == FGO_FRONTEND_STARTING) { if (target == 1 && index == 0) cancel_start(f); return; }
    if (f->phase != FGO_FRONTEND_MENU) return;
    if (f->dialog) { if (target == 2) { const int buttons = f->dialog == DLG_MESSAGE ? 1 : 2; if (index >= 0 && index < buttons) dialog_choose(f, index); } return; }
    switch (f->screen) {
    case SCR_MAIN: if (target == 0 && index >= 0 && index < M_COUNT && main_enabled(f, index)) { f->main_focus = index; activate_main(f, index); } break;
    case SCR_LOAD:
        if (target == 0 && index >= 0 && index <= (int)f->slot_count) { if (f->slot_focus == index) load_activate(f, LB_PLAY); else f->slot_focus = index; }
        else if (target == 1 && index >= 0 && index < LB_COUNT) { f->load_button = index; load_activate(f, index); }
        break;
    case SCR_ABOUT: if (target == 1) f->screen = SCR_MAIN; break;
    case SCR_CREATE:
        if (f->cr_checking) break;
        if (f->cr_step == CR_SLOT && target == 0 && index >= 0 && index <= (int)f->slot_count) { if (f->cr_slot_focus == index) create_choose_slot(f, index); else f->cr_slot_focus = index; }
        else if (f->cr_step == CR_NAME && target == 3 && index >= 0 && index / FGO_OSK_COLUMNS < fgo_osk_rows(f->osk_page)) {
            f->osk_row = index / FGO_OSK_COLUMNS; f->osk_col = index % FGO_OSK_COLUMNS; f->cr_field = 0; osk_press(f); }
        else if (f->cr_step == CR_NAME && target == 4 && index >= 0 && index < OSK_ACTIONS) { f->osk_row = fgo_osk_rows(f->osk_page); f->osk_col = index; f->cr_field = 0; osk_press(f); }
        else if (f->cr_step == CR_NAME && target == 5) f->cr_field = 1;
        else if (f->cr_step == CR_LOOK && target == 0 && (index == 0 || index == 1)) { f->cr_look = index; f->cr_button = 0; f->cr_step = CR_CONFIRM; }
        else if (f->cr_step == CR_LOOK && target == 1) create_back(f);
        else if (f->cr_step == CR_CONFIRM && target == 1 && (index == 0 || index == 1)) { f->cr_button = index; create_confirm(f); }
        break;
    }
}
void fgo_frontend_set_external(fgo_frontend *f, int on) { if (f) { f->external = on != 0; f->dirty = 1; } }
int fgo_frontend_external(const fgo_frontend *f) { return f && f->external; }

void fgo_frontend_present(fgo_frontend *f, uint64_t now, uint32_t vw, uint32_t vh, fgo_overlay_layer *layer) {
    if (!layer) return;
    memset(layer, 0, sizeof *layer);
    if (!f) return;
    f->now = now;
    if (!fgo_frontend_visible(f) || !vw || !vh) return;
    if (f->loading) {   /* the loading screen covers everything, whatever draws the menu underneath it */
        if (vw != f->vw || vh != f->vh) { f->vw = vw; f->vh = vh; f->k = fmaxf(0.6f, (float)vh / 720.0f); if (!fonts(f)) return; f->dirty = 1; }
        const uint32_t sig = (uint32_t)load_step(f) ^ (vw << 4) ^ (vh << 17);
        if (f->dirty || sig != f->load_sig) { draw_loading(f); f->dirty = 0; f->load_sig = sig; }
        if (!f->px) return;
        layer->x = 0; layer->y = 0; layer->w = f->vw; layer->h = f->vh; layer->pixels = f->px; layer->version = f->version;
        return;
    }
    /* drawn by the engine renderer: only the notice expiry is kept; the layer is the fallback of the screens it does not draw */
    if (f->external) {
        if (f->notice[0] && now >= f->notice_until && f->notice_until) { f->notice[0] = 0; f->notice_until = 0; }
        f->dirty = 1; return; }
    if (vw != f->vw || vh != f->vh) { f->vw = vw; f->vh = vh; f->k = fmaxf(0.6f, (float)vh / 720.0f); if (!fonts(f)) return; f->dirty = 1; }
    if (f->notice[0] && now >= f->notice_until && f->notice_until) { f->notice[0] = 0; f->notice_until = 0; f->dirty = 1; }
    if (f->dirty) {
        const clock_t t0 = clock(); draw(f); f->dirty = 0;
        const double ms = (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC; if (ms > f->counters.redraw_ms_max) f->counters.redraw_ms_max = ms;
    }
    if (!f->px) return;
    layer->x = 0; layer->y = 0; layer->w = f->vw; layer->h = f->vh; layer->pixels = f->px; layer->version = f->version;
}
void fgo_frontend_describe(const fgo_frontend *f, char *out, size_t bytes) {
    if (!out || !bytes) return;
    out[0] = 0; if (!f) return;
    size_t at = (size_t)snprintf(out, bytes, "frontend phase=%s screen=%s dialog=%s", phase_names[f->phase], screen_names[f->screen], dialog_names[f->dialog]);
    if (at < bytes && f->loading) at += (size_t)snprintf(out + at, bytes - at, " loading=step%d/4 task_state=%d", load_step(f) + 1, f->load_state == FGO_FRONTEND_NO_STATE ? -1 : (int)f->load_state);
    if (at < bytes && f->screen == SCR_MAIN && !f->dialog) at += (size_t)snprintf(out + at, bytes - at, " focus=\"%s\"", main_names[f->main_focus]);
    if (at < bytes && f->screen == SCR_LOAD) at += (size_t)snprintf(out + at, bytes - at, " slot=%d/%u button=%s", f->slot_focus, f->slot_count, load_button_names[f->load_button]);
    if (at < bytes && f->screen == SCR_CREATE) {
        char name[FGO_MASTER_NAME_UTF8_BYTES]; fgo_name_utf8(&f->cr_name, name, sizeof name);
        at += (size_t)snprintf(out + at, bytes - at, " step=%s create_slot=%d/%d name=\"%s\" cursor=%u field=%d osk=%d:%d,%d look=%s button=%d%s%s%s",
                               step_names[f->cr_step], f->cr_slot, f->cr_slot_focus, name, f->cr_name.cursor, f->cr_field, f->osk_page, f->osk_row, f->osk_col,
                               look_names[f->cr_look & 1], f->cr_button, f->cr_checking ? " checking" : "", f->cr_problem[0] ? " problem=" : "", f->cr_problem);
    }
    if (at < bytes && f->dialog) at += (size_t)snprintf(out + at, bytes - at, " dialog_focus=%d", f->dialog_focus);
    if (at < bytes) at += (size_t)snprintf(out + at, bytes - at, " slots=%u continue=%s game_main=%u playing=%s", f->slot_count,
                                            f->continue_slot >= 0 ? f->slots[f->continue_slot].id : "-", f->game_main, f->playing_id[0] ? f->playing_id : "-");
    if (at < bytes && f->notice[0]) snprintf(out + at, bytes - at, " notice=\"%s\"", f->notice);
}
