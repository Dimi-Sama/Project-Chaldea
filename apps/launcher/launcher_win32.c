/* FGO Arcade Portable launcher: the Windows front end (native controls, no toolkit).

   It draws a window and calls launcher_core.h and profile_store.h; it has no logic of its own about saves or the game.
   Every control does something real: a button that cannot act on the current selection is disabled, not decorative.

     fgo-launcher.exe [--config <launcher.cfg>]
     fgo-launcher.exe --selftest <report.txt> [--config <file>] [--select <slot>] [--click-play] [--picture <file.bmp>]
         builds the same window, optionally selects a slot and presses PLAY through the button's own message, waits for
         the launch to end, writes what the window shows to the report (and a picture of the launcher's own window, nothing
         else of the screen, to the .bmp) and exits (used by the test suite). */
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_RAND_S
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "launcher_core.h"
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

enum { ID_LIST = 100, ID_PLAY, ID_NEW, ID_LABEL, ID_IMPORT, ID_BACKUP, ID_RESTORE, ID_OPTIONS, ID_LOGS, ID_REFRESH, ID_DETAIL, ID_STATUS, ID_TITLE, ID_BUILD,
       ID_EDIT = 200, ID_OK, ID_CANCEL, ID_COMBO, ID_CHECK, ID_BROWSE, ID_PICK, ID_EDIT2, ID_BROWSE2, ID_TIMER = 1 };
enum { SLOT_MAX = 256 };

static fgo_launcher_config cfg;
static char config_path[FGO_LAUNCHER_PATH];
static fgo_profile_info slots[SLOT_MAX];
static uint32_t slot_count;
static fgo_launch *launch;
static fgo_launch_status launch_status;
static int have_status;
static HWND window, list, detail, status_box, play_button;
static HFONT font, font_big, font_bold;
static int dpi = 96;
static int S(int v) { return MulDiv(v, dpi, 96); }

/* ---- text ---- */
static const wchar_t *W(const char *utf8) {
    static wchar_t ring[8][2048]; static unsigned at; wchar_t *out = ring[at++ & 7];
    if (!MultiByteToWideChar(CP_UTF8, 0, utf8 ? utf8 : "", -1, out, 2048)) out[0] = 0;
    return out;
}
static void U(const wchar_t *wide, char *out, int capacity) { if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, capacity, NULL, NULL)) out[0] = 0; }
static void slashes(char *p) { for (; *p; ++p) if (*p == '\\') *p = '/'; }
static uint64_t entropy(void) { unsigned a = 0, b = 0; if (rand_s(&a) || rand_s(&b)) return 0; return (uint64_t)a << 32 | b; }
static int selftest_mode; static char selftest_messages[4096];
static void message(const wchar_t *text, UINT icon) {
    if (selftest_mode) {                                   /* nobody is there to press OK: the text goes into the report */
        size_t at = strlen(selftest_messages);
        if (at + 2 < sizeof selftest_messages) WideCharToMultiByte(CP_UTF8, 0, text, -1, selftest_messages + at, (int)(sizeof selftest_messages - at - 2), NULL, NULL);
        for (char *p = selftest_messages; *p; ++p) if (*p == '\r' || *p == '\n') *p = ' ';
        strcat(selftest_messages, "|");
        return;
    }
    MessageBoxW(window, text, L"FGO Arcade Portable", MB_OK | icon);
}
static void refused(const char *what, fgo_status st) {
    wchar_t text[700];
    swprintf(text, 700, L"%ls\n\n%ls", W(what), st == FGO_UNAVAILABLE ? L"Not available: there is nothing to copy, the name exists already, or the slot is in use by a running game."
             : st == FGO_INVALID ? L"Refused: a name or path is not valid, or the records do not verify. Nothing was overwritten."
             : L"A file operation failed. The destination was left as it was, or what had been created was removed.");
    message(text, MB_ICONWARNING);
}
static const wchar_t *state_text(const fgo_profile_info *p) {
    return p->state == FGO_PROFILE_REGISTERED ? L"Registered" : p->state == FGO_PROFILE_PROVISIONAL ? L"Registration unfinished"
         : p->state == FGO_PROFILE_EMPTY ? L"Empty slot" : L"DAMAGED";
}

/* ---- modal helpers: small owned windows with their own loop ---- */
typedef struct { int done, ok; HWND edit, edit2, combo, check, pick; } modal;
static LRESULT CALLBACK modal_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    modal *s = (modal *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_COMMAND && s) {
        if (LOWORD(w) == ID_OK) { s->ok = 1; s->done = 1; return 0; }
        if (LOWORD(w) == ID_CANCEL) { s->done = 1; return 0; }
        if (LOWORD(w) == ID_PICK && HIWORD(w) == LBN_DBLCLK) { s->ok = 1; s->done = 1; return 0; }
        if (LOWORD(w) == ID_BROWSE || LOWORD(w) == ID_BROWSE2) {
            HWND target = LOWORD(w) == ID_BROWSE ? s->edit : s->edit2; wchar_t path[MAX_PATH] = L"";
            if (LOWORD(w) == ID_BROWSE) {
                BROWSEINFOW bi; LPITEMIDLIST id; memset(&bi, 0, sizeof bi); bi.hwndOwner = h; bi.lpszTitle = L"Choose the directory"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
                if ((id = SHBrowseForFolderW(&bi))) { if (SHGetPathFromIDListW(id, path)) SetWindowTextW(target, path); CoTaskMemFree(id); }
            } else {
                OPENFILENAMEW of; memset(&of, 0, sizeof of); of.lStructSize = sizeof of; of.hwndOwner = h; of.lpstrFile = path; of.nMaxFile = MAX_PATH;
                of.lpstrFilter = L"Bindings (*.cfg)\0*.cfg\0All files\0*.*\0"; of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
                if (GetOpenFileNameW(&of)) SetWindowTextW(target, path);
            }
            return 0;
        }
    }
    if (m == WM_CLOSE && s) { s->done = 1; return 0; }
    return DefWindowProcW(h, m, w, l);
}
static HWND control(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int cx, int cy, int id) {
    HWND h = CreateWindowExW(!wcscmp(cls, L"EDIT") || !wcscmp(cls, L"LISTBOX") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(cx), S(cy), parent, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    return h;
}
static HWND modal_open(const wchar_t *title, int cx, int cy, modal *s) {
    RECT r; HWND h; GetWindowRect(window, &r);
    h = CreateWindowExW(WS_EX_DLGMODALFRAME, L"FgoLauncherModal", title, WS_POPUP | WS_CAPTION | WS_SYSMENU, r.left + S(60), r.top + S(60), S(cx), S(cy), window, NULL, GetModuleHandleW(NULL), NULL);
    memset(s, 0, sizeof *s); SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)s);
    return h;
}
static int modal_run(HWND h, modal *s) {
    MSG msg; EnableWindow(window, FALSE); ShowWindow(h, SW_SHOW);
    while (!s->done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { s->done = 1; continue; }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && GetFocus() != s->pick) { s->ok = 1; s->done = 1; continue; }
        if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(window, TRUE); SetForegroundWindow(window);
    return s->ok;
}
static int ask_text(const wchar_t *title, const wchar_t *prompt, const char *initial, char *out, int capacity) {
    modal s; HWND h = modal_open(title, 460, 170, &s); wchar_t wide[512]; int ok;
    control(h, L"STATIC", prompt, 0, 14, 12, 420, 36, 0);
    s.edit = control(h, L"EDIT", W(initial), WS_TABSTOP | ES_AUTOHSCROLL, 14, 52, 420, 24, ID_EDIT);
    control(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 250, 92, 88, 28, ID_OK); control(h, L"BUTTON", L"Cancel", WS_TABSTOP, 346, 92, 88, 28, ID_CANCEL);
    SendMessageW(s.edit, EM_SETLIMITTEXT, 90, 0); SetFocus(s.edit); SendMessageW(s.edit, EM_SETSEL, 0, -1);
    ok = modal_run(h, &s);
    GetWindowTextW(s.edit, wide, 512); U(wide, out, capacity);
    DestroyWindow(h);
    return ok;
}
static int ask_choice(const wchar_t *title, const wchar_t *prompt, char (*items)[FGO_PROFILE_BACKUP_BYTES], uint32_t count) {
    modal s; HWND h = modal_open(title, 460, 360, &s); int ok, index;
    control(h, L"STATIC", prompt, 0, 14, 12, 420, 52, 0);
    s.pick = control(h, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY, 14, 68, 420, 200, ID_PICK);
    for (uint32_t i = count; i-- > 0; ) SendMessageW(s.pick, LB_ADDSTRING, 0, (LPARAM)W(items[i]));   /* newest first */
    SendMessageW(s.pick, LB_SETCURSEL, 0, 0);
    control(h, L"BUTTON", L"Restore", WS_TABSTOP | BS_DEFPUSHBUTTON, 250, 282, 88, 28, ID_OK); control(h, L"BUTTON", L"Cancel", WS_TABSTOP, 346, 282, 88, 28, ID_CANCEL);
    SetFocus(s.pick);
    ok = modal_run(h, &s);
    index = (int)SendMessageW(s.pick, LB_GETCURSEL, 0, 0);
    DestroyWindow(h);
    return ok && index >= 0 && (uint32_t)index < count ? (int)(count - 1 - (uint32_t)index) : -1;
}
static int ask_folder(const wchar_t *title, char *out, int capacity) {
    BROWSEINFOW bi; LPITEMIDLIST id; wchar_t path[MAX_PATH] = L""; memset(&bi, 0, sizeof bi);
    bi.hwndOwner = window; bi.lpszTitle = title; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    if (!(id = SHBrowseForFolderW(&bi))) return 0;
    if (!SHGetPathFromIDListW(id, path)) path[0] = 0;
    CoTaskMemFree(id); U(path, out, capacity); slashes(out);
    return out[0] != 0;
}

/* ---- the slot list ---- */
static int selected_index(void) { int i = (int)SendMessageW(list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED); return i >= 0 && (uint32_t)i < slot_count ? i : -1; }
static void set_cell(int row, int column, const wchar_t *text) { LVITEMW it; memset(&it, 0, sizeof it); it.iSubItem = column; it.pszText = (wchar_t *)text; SendMessageW(list, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&it); }
static void show_selection(void) {
    int i = selected_index(); wchar_t text[1400]; const fgo_profile_info *p; BOOL busy = launch != NULL && launch_status.phase != FGO_LAUNCH_ENDED;
    if (i < 0) {
        SetWindowTextW(detail, slot_count ? L"Select a Master to play." : L"No Master slots yet.\r\n\r\nCreate a new profile: the original game then registers a new Master in it.\r\nOr import the Master of an earlier developer session.");
        EnableWindow(play_button, FALSE);
        for (int id = ID_LABEL; id <= ID_RESTORE; ++id) if (id != ID_IMPORT) EnableWindow(GetDlgItem(window, id), FALSE);
        return;
    }
    p = &slots[i];
    swprintf(text, 1400, L"Master:\t%ls\r\nSave:\t%ls%ls%ls\r\nCards:\t%u owned, %u issued digitally\r\nLabel:\t%ls\r\nSlot:\t%ls%ls%ls",
             p->master_name[0] ? W(p->master_name) : p->state == FGO_PROFILE_EMPTY ? L"(none yet: the game will run its new-player registration)" : L"(unreadable)",
             state_text(p), p->problem[0] ? L": " : L"", W(p->problem), (unsigned)p->card_count, (unsigned)p->issued_count,
             p->label[0] ? W(p->label) : L"(no label)", W(p->id), p->in_use ? L"\r\n\r\nThis slot is in use by a running game." : L"",
             p->recovered_records ? L"\r\n\r\nA record was read from its older generation (an interrupted write was recovered)." : L"");
    SetWindowTextW(detail, text);
    EnableWindow(play_button, !busy && !p->in_use && p->state != FGO_PROFILE_DAMAGED);
    EnableWindow(GetDlgItem(window, ID_LABEL), TRUE);
    EnableWindow(GetDlgItem(window, ID_BACKUP), !p->in_use && (p->state == FGO_PROFILE_REGISTERED || p->state == FGO_PROFILE_PROVISIONAL));
    EnableWindow(GetDlgItem(window, ID_RESTORE), !p->in_use);
    if (strcmp(cfg.selected, p->id)) { strcpy(cfg.selected, p->id); fgo_launcher_config_save(config_path, &cfg); }
}
static void refresh(const char *select) {
    char want[FGO_PROFILE_ID_BYTES]; uint32_t count = 0; int chosen = -1;
    strcpy(want, select && *select ? select : cfg.selected);
    SendMessageW(list, LVM_DELETEALLITEMS, 0, 0); slot_count = 0;
    if (fgo_profile_list(cfg.profiles, slots, SLOT_MAX, &count) == FGO_OK) slot_count = count < SLOT_MAX ? count : SLOT_MAX;
    for (uint32_t i = 0; i < slot_count; ++i) {
        LVITEMW it; wchar_t cards[32]; const fgo_profile_info *p = &slots[i];
        memset(&it, 0, sizeof it); it.mask = LVIF_TEXT; it.iItem = (int)i; it.pszText = (wchar_t *)(p->master_name[0] ? W(p->master_name) : L"\x2014");
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&it);
        set_cell((int)i, 1, W(p->label)); set_cell((int)i, 2, p->in_use ? L"In use" : state_text(p));
        swprintf(cards, 32, L"%u", (unsigned)p->card_count); set_cell((int)i, 3, p->state == FGO_PROFILE_REGISTERED ? cards : L"");
        set_cell((int)i, 4, W(p->id));
        if (!strcmp(p->id, want)) chosen = (int)i;
    }
    if (chosen < 0 && slot_count == 1) chosen = 0;
    if (chosen >= 0) { LVITEMW it; memset(&it, 0, sizeof it); it.stateMask = it.state = LVIS_SELECTED | LVIS_FOCUSED; SendMessageW(list, LVM_SETITEMSTATE, (WPARAM)chosen, (LPARAM)&it); SendMessageW(list, LVM_ENSUREVISIBLE, (WPARAM)chosen, FALSE); }
    show_selection();
}
static void show_status(void) {
    wchar_t text[2200]; char problem[FGO_LAUNCHER_TEXT];
    if (!have_status) {
        if (fgo_launcher_config_check(&cfg, problem) != FGO_OK) swprintf(text, 2200, L"The game cannot be started with the current settings:\r\n%ls\r\nOpen Options to correct the paths.", W(problem));
        else swprintf(text, 2200, L"Ready. No session has been started from this launcher yet.");
    } else {
        const fgo_launch_status *s = &launch_status; char crash[40] = "";
        if (s->phase == FGO_LAUNCH_ENDED) snprintf(crash, sizeof crash, s->outcome == FGO_OUTCOME_CRASHED ? "Crash: yes. " : s->outcome == FGO_OUTCOME_START_FAILED ? "Start failed. " : "Crash: no. ");
        swprintf(text, 2200, L"%ls\r\n%ls%ls\r\n%ls%ls%ls%ls%ls", W(s->summary), W(crash), W(s->detail), s->gamepad[0] ? L"Controller: " : L"", W(s->gamepad), s->gamepad[0] ? L"\r\n" : L"",
                 s->session_dir[0] ? L"Session log: " : L"", W(s->session_dir));
    }
    SetWindowTextW(status_box, text);
}

/* ---- actions ---- */
static void do_play(void) {
    int i = selected_index(); char problem[FGO_LAUNCHER_TEXT];
    if (i < 0 || (launch && launch_status.phase != FGO_LAUNCH_ENDED)) return;
    if (launch) { fgo_launcher_close(launch); launch = NULL; }
    if (fgo_launcher_start(&cfg, slots[i].id, "", (uint64_t)time(NULL), &launch, problem) != FGO_OK) {
        launch = NULL; message(W(problem), MB_ICONWARNING); refresh(NULL); return;
    }
    fgo_launcher_poll(launch, &launch_status); have_status = 1;
    EnableWindow(play_button, FALSE); SetWindowTextW(play_button, L"RUNNING...");
    show_status(); SetTimer(window, ID_TIMER, 400, NULL);
}
static void on_timer(void) {
    if (!launch) { KillTimer(window, ID_TIMER); return; }
    fgo_launcher_poll(launch, &launch_status); show_status();
    if (launch_status.phase == FGO_LAUNCH_ENDED) {
        KillTimer(window, ID_TIMER); fgo_launcher_close(launch); launch = NULL;
        SetWindowTextW(play_button, L"PLAY"); refresh(NULL);
        if (launch_status.outcome >= FGO_OUTCOME_STOPPED) FlashWindow(window, TRUE);
    }
}
static void do_new(void) {
    char label[FGO_PROFILE_LABEL_BYTES] = "", id[FGO_PROFILE_ID_BYTES]; fgo_status st = FGO_UNAVAILABLE;
    if (!ask_text(L"New profile", L"A label for the new slot (optional). The Master's own name is chosen in the game, at registration.", "", label, sizeof label)) return;
    if (!fgo_profile_label_valid(label)) { message(L"That label cannot be used.", MB_ICONWARNING); return; }
    for (unsigned k = 0; k < 8 && st == FGO_UNAVAILABLE; ++k) st = fgo_profile_create(cfg.profiles, label, entropy(), (uint64_t)time(NULL), id);
    if (st != FGO_OK) { refused("The new slot could not be created.", st); return; }
    refresh(id);
}
static void do_label(void) {
    int i = selected_index(); char label[FGO_PROFILE_LABEL_BYTES]; fgo_status st;
    if (i < 0) return;
    if (!ask_text(L"Rename label", L"The launcher's label for this slot. The Master's name inside the game is not changed.", slots[i].label, label, sizeof label)) return;
    if ((st = fgo_profile_set_label(cfg.profiles, slots[i].id, label)) != FGO_OK) { refused("The label was not changed.", st); return; }
    refresh(slots[i].id);
}
static void do_import(void) {
    char session[FGO_LAUNCHER_PATH], state[FGO_LAUNCHER_PATH], label[FGO_PROFILE_LABEL_BYTES] = "Imported", id[FGO_PROFILE_ID_BYTES] = ""; fgo_status st = FGO_UNAVAILABLE; wchar_t text[900];
    if (!ask_folder(L"Choose the session directory to import (for example build\\boot-p2\\portable-play-...). It is only read; the Master goes into a NEW slot.", session, sizeof session)) return;
    if (!ask_text(L"Import", L"A label for the new slot that will hold the imported Master.", label, label, sizeof label)) return;
    snprintf(state, sizeof state, "%s/state", session);
    for (unsigned k = 0; k < 8; ++k) {
        uint64_t e = entropy(); char probe[FGO_PROFILE_ID_BYTES]; fgo_profile_info info;
        st = fgo_profile_import(cfg.profiles, state, label, e, (uint64_t)time(NULL), id);
        snprintf(probe, sizeof probe, "m-%012llx", (unsigned long long)(e & 0xffffffffffffULL));
        if (st != FGO_UNAVAILABLE || fgo_profile_inspect(cfg.profiles, probe, &info) != FGO_OK) break;   /* retry only when the id was taken */
    }
    if (st == FGO_UNAVAILABLE) { message(L"That directory holds no registered Master. Nothing was created.", MB_ICONWARNING); return; }
    if (st != FGO_OK) { refused("The session was not imported. No slot was created.", st); return; }
    swprintf(text, 900, L"The Master was imported into the new slot %ls and verified.\nThe session directory was not changed.", W(id));
    message(text, MB_ICONINFORMATION); refresh(id);
}
static void do_backup(void) {
    int i = selected_index(); char name[FGO_PROFILE_BACKUP_BYTES]; fgo_status st; wchar_t text[400];
    if (i < 0) return;
    if ((st = fgo_profile_backup(cfg.profiles, slots[i].id, "manual", (uint64_t)time(NULL), name)) != FGO_OK) { refused("No backup was made.", st); refresh(NULL); return; }
    swprintf(text, 400, L"Backup %ls was written and verified.", W(name)); message(text, MB_ICONINFORMATION);
}
static void do_restore(void) {
    static char names[512][FGO_PROFILE_BACKUP_BYTES]; int i = selected_index(), pick; uint32_t count = 0; char safety[FGO_PROFILE_BACKUP_BYTES], id[FGO_PROFILE_ID_BYTES] = ""; fgo_status st; wchar_t text[900];
    if (i < 0) return;
    if (fgo_profile_backup_list(cfg.profiles, slots[i].id, names, 512, &count) != FGO_OK || !count) { message(L"This slot has no backups.", MB_ICONINFORMATION); return; }
    if (count > 512) count = 512;
    pick = ask_choice(L"Restore a backup", slots[i].state == FGO_PROFILE_DAMAGED
        ? L"This slot is damaged and is never overwritten: the backup you choose is restored into a NEW slot." : L"Choose the backup to restore (newest first). The current save is backed up first.", names, count);
    if (pick < 0) return;
    if (slots[i].state == FGO_PROFILE_DAMAGED) {
        st = FGO_UNAVAILABLE;
        for (unsigned k = 0; k < 8 && st == FGO_UNAVAILABLE; ++k) st = fgo_profile_restore_new(cfg.profiles, slots[i].id, names[pick], "Recovered", entropy(), (uint64_t)time(NULL), id);
        if (st != FGO_OK) { refused("The backup was not restored. No slot was created.", st); return; }
        swprintf(text, 900, L"Backup %ls was restored into the new slot %ls and verified. The damaged slot was left as it is.", W(names[pick]), W(id));
        message(text, MB_ICONINFORMATION); refresh(id); return;
    }
    swprintf(text, 900, L"Replace the save of this slot (%ls) with backup %ls?\n\nThe current save is backed up first, so this can be undone.", slots[i].master_name[0] ? W(slots[i].master_name) : W(slots[i].id), W(names[pick]));
    if (MessageBoxW(window, text, L"Restore a backup", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return;
    st = fgo_profile_restore(cfg.profiles, slots[i].id, names[pick], (uint64_t)time(NULL), safety);
    if (st != FGO_OK) { refused(safety[0] ? "The restore failed. The previous save is in the newest backup tagged prerestore." : "The backup was not restored; the save was not changed.", st); refresh(NULL); return; }
    swprintf(text, 900, L"Backup %ls was restored and verified.%ls%ls", W(names[pick]), safety[0] ? L"\nThe previous save was kept as backup " : L"", W(safety));
    message(text, MB_ICONINFORMATION); refresh(slots[i].id);
}
static void do_options(void) {
    modal s; HWND h = modal_open(L"Options", 560, 330, &s); wchar_t wide[FGO_LAUNCHER_PATH]; fgo_launcher_config next = cfg; int ok, pick; static const wchar_t *const pads[] = { L"auto", L"sdl3", L"xinput", L"none" };
    control(h, L"STATIC", L"Controller input:", 0, 14, 16, 150, 20, 0);
    s.combo = control(h, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, 170, 12, 150, 200, ID_COMBO);
    for (int k = 0; k < 4; ++k) { SendMessageW(s.combo, CB_ADDSTRING, 0, (LPARAM)pads[k]); if (!wcscmp(pads[k], W(cfg.gamepad))) SendMessageW(s.combo, CB_SETCURSEL, (WPARAM)k, 0); }
    control(h, L"STATIC", L"(auto: SDL3 when built in, otherwise XInput; none: keyboard and mouse only)", 0, 14, 42, 520, 20, 0);
    control(h, L"STATIC", L"Profiles directory (the Master slots):", 0, 14, 72, 520, 20, 0);
    s.edit = control(h, L"EDIT", W(cfg.profiles), WS_TABSTOP | ES_AUTOHSCROLL, 14, 94, 430, 24, ID_EDIT); control(h, L"BUTTON", L"Browse...", WS_TABSTOP, 452, 93, 84, 26, ID_BROWSE);
    control(h, L"STATIC", L"Input bindings file (optional; empty = default keys and buttons):", 0, 14, 130, 520, 20, 0);
    s.edit2 = control(h, L"EDIT", W(cfg.input_config), WS_TABSTOP | ES_AUTOHSCROLL, 14, 152, 430, 24, ID_EDIT2); control(h, L"BUTTON", L"Browse...", WS_TABSTOP, 452, 151, 84, 26, ID_BROWSE2);
    s.check = control(h, L"BUTTON", L"Developer diagnostics: run the frame profiler (lowers the frame rate)", WS_TABSTOP | BS_AUTOCHECKBOX, 14, 192, 520, 22, ID_CHECK);
    SendMessageW(s.check, BM_SETCHECK, cfg.developer ? BST_CHECKED : BST_UNCHECKED, 0);
    control(h, L"STATIC", L"The game window is placed by the game itself (borderless on a 1920x1080 desktop, framed on a larger one).", 0, 14, 222, 520, 34, 0);
    control(h, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 350, 258, 88, 28, ID_OK); control(h, L"BUTTON", L"Cancel", WS_TABSTOP, 446, 258, 88, 28, ID_CANCEL);
    ok = modal_run(h, &s);
    pick = (int)SendMessageW(s.combo, CB_GETCURSEL, 0, 0);
    GetWindowTextW(s.edit, wide, FGO_LAUNCHER_PATH); U(wide, next.profiles, sizeof next.profiles); slashes(next.profiles);
    GetWindowTextW(s.edit2, wide, FGO_LAUNCHER_PATH); U(wide, next.input_config, sizeof next.input_config); slashes(next.input_config);
    next.developer = SendMessageW(s.check, BM_GETCHECK, 0, 0) == BST_CHECKED;
    DestroyWindow(h);
    if (!ok) return;
    if (pick >= 0 && pick < 4) U(pads[pick], next.gamepad, sizeof next.gamepad);
    { char check[FGO_LAUNCHER_PATH]; fgo_profile_info probe; uint32_t n = 0;
      if (fgo_profile_dir(next.profiles, "probe", check) != FGO_OK || fgo_profile_list(next.profiles, &probe, 0, &n) != FGO_OK) { message(L"The profiles directory must be an absolute path. Nothing was changed.", MB_ICONWARNING); return; } }
    if (strcmp(next.profiles, cfg.profiles)) next.selected[0] = 0;
    if (fgo_launcher_config_save(config_path, &next) != FGO_OK) { message(L"The settings could not be saved. Nothing was changed.", MB_ICONWARNING); return; }
    cfg = next; refresh(NULL); show_status();
}
static void do_logs(void) {
    const char *dir = have_status && launch_status.session_dir[0] ? launch_status.session_dir : cfg.sessions; char path[FGO_LAUNCHER_PATH];
    snprintf(path, sizeof path, "%s", dir); for (char *p = path; *p; ++p) if (*p == '/') *p = '\\';
    if ((INT_PTR)ShellExecuteW(window, L"open", W(path), NULL, NULL, SW_SHOWNORMAL) <= 32) message(L"The folder does not exist yet: no session has been started.", MB_ICONINFORMATION);
}

/* ---- the window ---- */
static void build_info(wchar_t *out, int capacity) {
    WIN32_FILE_ATTRIBUTE_DATA d; SYSTEMTIME utc, local;
    if (!GetFileAttributesExW(W(cfg.runner), GetFileExInfoStandard, &d)) { swprintf(out, capacity, L"Game: not found (%ls)", W(cfg.runner)); return; }
    FileTimeToSystemTime(&d.ftLastWriteTime, &utc); SystemTimeToTzSpecificLocalTime(NULL, &utc, &local);
    swprintf(out, capacity, L"Launcher 0.1  \x00b7  game runner built %04u-%02u-%02u %02u:%02u  \x00b7  the original game runs in its own window",
             local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
}
static void create_controls(HWND h) {
    static const struct { const wchar_t *text; int width; } columns[] = { { L"Master", 150 }, { L"Label", 150 }, { L"Save", 150 }, { L"Cards", 54 }, { L"Slot", 120 } };
    static const struct { int id; const wchar_t *text; } buttons[] = { { ID_NEW, L"New profile..." }, { ID_LABEL, L"Rename label..." }, { ID_IMPORT, L"Import session..." },
        { ID_BACKUP, L"Back up" }, { ID_RESTORE, L"Restore backup..." }, { ID_OPTIONS, L"Options..." }, { ID_LOGS, L"Open logs folder" }, { ID_REFRESH, L"Refresh" } };
    wchar_t info[400]; HWND title, build; int tabs[1];
    window = h;
    title = control(h, L"STATIC", L"FGO Arcade Portable", 0, 16, 10, 500, 34, ID_TITLE); SendMessageW(title, WM_SETFONT, (WPARAM)font_big, TRUE);
    build_info(info, 400); build = control(h, L"STATIC", info, 0, 18, 46, 820, 18, ID_BUILD); (void)build;
    list = control(h, WC_LISTVIEWW, L"", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 16, 72, 640, 210, ID_LIST);
    SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    for (int k = 0; k < 5; ++k) { LVCOLUMNW c; memset(&c, 0, sizeof c); c.mask = LVCF_TEXT | LVCF_WIDTH; c.pszText = (wchar_t *)columns[k].text; c.cx = S(columns[k].width); SendMessageW(list, LVM_INSERTCOLUMNW, (WPARAM)k, (LPARAM)&c); }
    detail = control(h, L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL, 16, 290, 640, 132, ID_DETAIL);
    tabs[0] = 36; SendMessageW(detail, EM_SETTABSTOPS, 1, (LPARAM)tabs);
    play_button = control(h, L"BUTTON", L"PLAY", WS_TABSTOP | BS_DEFPUSHBUTTON, 672, 72, 172, 56, ID_PLAY); SendMessageW(play_button, WM_SETFONT, (WPARAM)font_bold, TRUE);
    for (int k = 0; k < 8; ++k) control(h, L"BUTTON", buttons[k].text, WS_TABSTOP, 672, 140 + k * 35 + (k >= 5 ? 6 : 0), 172, 30, buttons[k].id);
    control(h, L"STATIC", L"Last launch", 0, 16, 430, 300, 18, 0);
    status_box = control(h, L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL, 16, 450, 828, 96, ID_STATUS);
}
static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: create_controls(h); return 0;
    case WM_TIMER: on_timer(); return 0;
    case WM_NOTIFY: { NMHDR *n = (NMHDR *)l;
        if (n->idFrom == ID_LIST && n->code == LVN_ITEMCHANGED && (((NMLISTVIEW *)l)->uChanged & LVIF_STATE)) show_selection();
        if (n->idFrom == ID_LIST && n->code == NM_DBLCLK && IsWindowEnabled(play_button)) do_play();
        return 0; }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_PLAY: do_play(); break; case ID_NEW: do_new(); break; case ID_LABEL: do_label(); break; case ID_IMPORT: do_import(); break;
        case ID_BACKUP: do_backup(); break; case ID_RESTORE: do_restore(); break; case ID_OPTIONS: do_options(); break; case ID_LOGS: do_logs(); break;
        case ID_REFRESH: refresh(NULL); show_status(); break; }
        return 0;
    case WM_ACTIVATE: if (LOWORD(w) != WA_INACTIVE && list && !(launch && launch_status.phase != FGO_LAUNCH_ENDED) && IsWindowEnabled(h)) refresh(NULL); return 0;
    case WM_CLOSE:
        if (launch && launch_status.phase != FGO_LAUNCH_ENDED &&
            MessageBoxW(h, L"The game is still running. Close the launcher anyway?\n\nThe game keeps running and keeps its slot locked until it ends.", L"FGO Arcade Portable", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return 0;
        DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

/* ---- self test: what the window shows, as text ---- */
static void dump(FILE *f) {
    wchar_t wide[2400]; char text[4800];
    GetWindowTextW(window, wide, 200); U(wide, text, sizeof text); fprintf(f, "window=%s\nrows=%u\n", text, (unsigned)slot_count);
    for (uint32_t i = 0; i < slot_count; ++i) {
        fprintf(f, "row%u=", (unsigned)i);
        for (int c = 0; c < 5; ++c) { LVITEMW it; memset(&it, 0, sizeof it); it.iSubItem = c; it.pszText = wide; it.cchTextMax = 400; SendMessageW(list, LVM_GETITEMTEXTW, (WPARAM)i, (LPARAM)&it); U(wide, text, sizeof text); fprintf(f, "%s%s", c ? "|" : "", text); }
        fprintf(f, "\n");
    }
    fprintf(f, "selected=%d\nplay_enabled=%d\nbackup_enabled=%d\n", selected_index(), IsWindowEnabled(play_button) ? 1 : 0, IsWindowEnabled(GetDlgItem(window, ID_BACKUP)) ? 1 : 0);
    GetWindowTextW(detail, wide, 2400); U(wide, text, sizeof text); for (char *p = text; *p; ++p) if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' '; fprintf(f, "detail=%s\n", text);
    GetWindowTextW(status_box, wide, 2400); U(wide, text, sizeof text); for (char *p = text; *p; ++p) if (*p == '\r' || *p == '\n') *p = ' '; fprintf(f, "status=%s\n", text);
    fprintf(f, "messages=%s\n", selftest_messages);
    if (have_status) fprintf(f, "outcome=%u\nexit_code=%u\nsession=%s\nslot=%s\n", (unsigned)launch_status.outcome, launch_status.exit_code, launch_status.session_dir, launch_status.slot);
}

/* A picture of this window only (PrintWindow into a memory bitmap), as a 24-bit BMP. */
static void picture(const wchar_t *path) {
    RECT r; HDC screen, mem; HBITMAP bitmap; BITMAPINFO bi; BITMAPFILEHEADER fh; unsigned char *pixels; int width, height, row; FILE *f;
    GetWindowRect(window, &r); width = r.right - r.left; height = r.bottom - r.top; row = (width * 3 + 3) & ~3;
    screen = GetDC(NULL); mem = CreateCompatibleDC(screen); bitmap = CreateCompatibleBitmap(screen, width, height); SelectObject(mem, bitmap);
    PrintWindow(window, mem, 2 /* PW_RENDERFULLCONTENT */);
    memset(&bi, 0, sizeof bi); bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = width; bi.bmiHeader.biHeight = height; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24;
    pixels = malloc((size_t)row * (size_t)height);
    if (pixels && GetDIBits(mem, bitmap, 0, (UINT)height, pixels, &bi, DIB_RGB_COLORS) && (f = _wfopen(path, L"wb"))) {
        memset(&fh, 0, sizeof fh); fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader; fh.bfSize = fh.bfOffBits + (DWORD)(row * height);
        fwrite(&fh, sizeof fh, 1, f); fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f); fwrite(pixels, 1, (size_t)row * (size_t)height, f); fclose(f);
    }
    free(pixels); DeleteObject(bitmap); DeleteDC(mem); ReleaseDC(NULL, screen);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show) {
    int argc = 0; wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc); wchar_t exe[FGO_LAUNCHER_PATH]; char exe_dir[FGO_LAUNCHER_PATH], selftest[FGO_LAUNCHER_PATH] = "", shot[FGO_LAUNCHER_PATH] = "", select[FGO_PROFILE_ID_BYTES] = "";
    int click = 0; WNDCLASSW wc; INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES }; NONCLIENTMETRICSW ncm; RECT r; MSG msg; HDC dc;
    (void)previous; (void)command;
    SetProcessDPIAware(); InitCommonControlsEx(&icc); CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    dc = GetDC(NULL); dpi = GetDeviceCaps(dc, LOGPIXELSY); ReleaseDC(NULL, dc);
    GetModuleFileNameW(NULL, exe, FGO_LAUNCHER_PATH); U(exe, exe_dir, sizeof exe_dir); slashes(exe_dir);
    { char *slash = strrchr(exe_dir, '/'); if (slash) *slash = 0; }
    snprintf(config_path, sizeof config_path, "%s/launcher.cfg", exe_dir);
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--config") && i + 1 < argc) { U(argv[++i], config_path, sizeof config_path); slashes(config_path); }
        else if (!wcscmp(argv[i], L"--selftest") && i + 1 < argc) { U(argv[++i], selftest, sizeof selftest); slashes(selftest); selftest_mode = 1; }
        else if (!wcscmp(argv[i], L"--select") && i + 1 < argc) U(argv[++i], select, sizeof select);
        else if (!wcscmp(argv[i], L"--click-play")) click = 1;
        else if (!wcscmp(argv[i], L"--picture") && i + 1 < argc) { U(argv[++i], shot, sizeof shot); slashes(shot); }
    }
    if (fgo_launcher_config_default(exe_dir, &cfg) != FGO_OK) { MessageBoxW(NULL, L"The launcher's own directory cannot be used as an installation.", L"FGO Arcade Portable", MB_ICONERROR); return 2; }
    fgo_launcher_config_load(config_path, &cfg);                       /* a missing file keeps the defaults */
    have_status = fgo_launcher_last(&cfg, &launch_status) == FGO_OK;

    memset(&ncm, 0, sizeof ncm); ncm.cbSize = sizeof ncm; SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    font = CreateFontIndirectW(&ncm.lfMessageFont);
    { LOGFONTW big = ncm.lfMessageFont; big.lfHeight = -S(22); big.lfWeight = FW_SEMIBOLD; font_big = CreateFontIndirectW(&big); big.lfHeight = -S(18); big.lfWeight = FW_BOLD; font_bold = CreateFontIndirectW(&big); }
    memset(&wc, 0, sizeof wc); wc.hInstance = instance; wc.hCursor = LoadCursorW(NULL, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.lpfnWndProc = main_proc; wc.lpszClassName = L"FgoLauncherMain"; RegisterClassW(&wc);
    wc.lpfnWndProc = modal_proc; wc.lpszClassName = L"FgoLauncherModal"; RegisterClassW(&wc);
    r.left = 0; r.top = 0; r.right = S(860); r.bottom = S(562); AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    CreateWindowExW(0, L"FgoLauncherMain", L"FGO Arcade Portable Launcher", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, instance, NULL);
    if (!window) return 2;
    refresh(select[0] && fgo_profile_id_valid(select) ? select : NULL); show_status();   /* a slot chosen on the command line is a selection like any other */
    ShowWindow(window, selftest[0] ? SW_SHOWNOACTIVATE : show); UpdateWindow(window);

    if (selftest[0]) {
        FILE *f; DWORD deadline;
        for (unsigned i = 0; i < 20 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); ++i) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (click) {
            if (IsWindowEnabled(play_button)) SendMessageW(play_button, BM_CLICK, 0, 0);
            deadline = GetTickCount() + 1800000u;
            while (launch && launch_status.phase != FGO_LAUNCH_ENDED && (int)(deadline - GetTickCount()) > 0) {
                while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
                Sleep(50);
            }
            for (unsigned i = 0; i < 20 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); ++i) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        if (!(f = _wfopen(W(selftest), L"wb"))) return 3;
        dump(f); fclose(f);
        if (shot[0]) { RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN); picture(W(shot)); }
        DestroyWindow(window);
        return 0;
    }
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return 0;
}
