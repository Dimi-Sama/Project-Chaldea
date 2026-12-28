/* fgo-profiles: command-line management of the local Master slots (src/runtime/profile_store.h).

     fgo-profiles list        <root>                         every slot, oldest first
     fgo-profiles inspect     <root> <id>
     fgo-profiles path        <root> <id>                    the slot directory (what FGO_PORTABLE_PROFILE_DIR takes)
     fgo-profiles create      <root> [label]                 a new, empty slot; prints its id
     fgo-profiles label       <root> <id> <label>            launcher-side label only
     fgo-profiles backup      <root> <id> [tag]              prints the backup's name
     fgo-profiles autobackup  <root> <id>                    a backup tagged "auto", only if the save changed since the newest one
     fgo-profiles backups     <root> <id>
     fgo-profiles restore     <root> <id> <backup>           the current save is backed up first
     fgo-profiles restore-new <root> <id> <backup> [label]   a backup into a NEW slot (the way back from a damaged slot)
     fgo-profiles import      <root> <session-dir> [label]   the Master of a developer session into a NEW slot

   <root> is the profiles directory (absolute or relative to the current directory). Lines are tab separated and start
   with the slot id, so scripts can read them. Exit codes: 0 done, 1 refused (the message says why), 2 usage,
   3 the slot is in use by a running game. Nothing here edits a Master: records are only copied whole and verified. */
#define _CRT_RAND_S
#define _CRT_SECURE_NO_WARNINGS
#include "profile_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <limits.h>
#include <unistd.h>
#endif

static int absolute(const char *in, char out[FGO_PROFILE_PATH_BYTES]) {
#ifdef _WIN32
    wchar_t wide[FGO_PROFILE_PATH_BYTES], full[FGO_PROFILE_PATH_BYTES]; DWORD n;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, wide, FGO_PROFILE_PATH_BYTES)) return 0;
    n = GetFullPathNameW(wide, FGO_PROFILE_PATH_BYTES, full, NULL);
    if (!n || n >= FGO_PROFILE_PATH_BYTES) return 0;
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, full, -1, out, FGO_PROFILE_PATH_BYTES, NULL, NULL) != 0;
#else
    if (in[0] == '/') return snprintf(out, FGO_PROFILE_PATH_BYTES, "%s", in) < FGO_PROFILE_PATH_BYTES;
    { char cwd[PATH_MAX]; if (!getcwd(cwd, sizeof cwd)) return 0; return snprintf(out, FGO_PROFILE_PATH_BYTES, "%s/%s", cwd, in) < FGO_PROFILE_PATH_BYTES; }
#endif
}
static uint64_t entropy(void) {
#ifdef _WIN32
    unsigned a = 0, b = 0; if (rand_s(&a) || rand_s(&b)) return 0; return (uint64_t)a << 32 | b;
#else
    uint64_t v = 0; FILE *f = fopen("/dev/urandom", "rb"); if (f) { if (fread(&v, sizeof v, 1, f) != 1) v = 0; fclose(f); } return v;
#endif
}
static const char *state_name(fgo_profile_state s) {
    return s == FGO_PROFILE_EMPTY ? "empty" : s == FGO_PROFILE_PROVISIONAL ? "unfinished" : s == FGO_PROFILE_REGISTERED ? "registered" : "DAMAGED";
}
static void print_info(const fgo_profile_info *p) {
    printf("%s\t%s\tname=%s\tcards=%u\tissued=%u\tlabel=%s\tcreated=%llu%s%s%s%s\n", p->id, state_name(p->state), p->master_name, (unsigned)p->card_count,
           (unsigned)p->issued_count, p->label, (unsigned long long)p->created_unix, p->in_use ? "\tin-use" : "",
           p->recovered_records ? "\trecovered-from-older-generation" : "", p->problem[0] ? "\tproblem=" : "", p->problem);
}
static int refused(fgo_status st, const char *what) {
    if (st == FGO_UNAVAILABLE) fprintf(stderr, "%s: not available (no such slot or backup, nothing to copy, an id that exists already, or the slot is in use by a running game)\n", what);
    else if (st == FGO_INVALID) fprintf(stderr, "%s: refused (a bad name or path, or records that do not verify; nothing was overwritten)\n", what);
    else fprintf(stderr, "%s: failed with status %u (a file operation failed; the destination was left as it was or removed)\n", what, (unsigned)st);
    return 1;
}
static int usage(void) {
    fprintf(stderr, "usage: fgo-profiles list|inspect|path|create|label|backup|autobackup|backups|restore|restore-new|import <root> ... (see apps/profiles/fgo_profiles.c)\n");
    return 2;
}
/* A new slot id from fresh random numbers; an id that exists is never reused. */
static fgo_status with_new_id(fgo_status (*make)(void *, uint64_t, char *), void *user, char id[FGO_PROFILE_ID_BYTES]) {
    fgo_status st = FGO_UNAVAILABLE;
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        uint64_t e = entropy(); if (!e) return FGO_UNAVAILABLE;
        st = make(user, e, id);
        if (st != FGO_UNAVAILABLE) break;
    }
    return st;
}
typedef struct { const char *root, *a, *b, *label; uint64_t now; } job;
static fgo_status make_create(void *u, uint64_t e, char *id) { job *j = u; return fgo_profile_create(j->root, j->label, e, j->now, id); }
static fgo_status make_import(void *u, uint64_t e, char *id) {
    job *j = u; fgo_status st = fgo_profile_import(j->root, j->a, j->label, e, j->now, id);
    /* UNAVAILABLE also means "no registered Master there": only an existing id is worth another number. */
    if (st == FGO_UNAVAILABLE) { char dir[FGO_PROFILE_PATH_BYTES], probe[FGO_PROFILE_ID_BYTES]; fgo_profile_info info;
        snprintf(probe, sizeof probe, "m-%012llx", (unsigned long long)(e & UINT64_C(0xffffffffffff)));
        if (fgo_profile_dir(j->root, probe, dir) == FGO_OK && fgo_profile_inspect(j->root, probe, &info) == FGO_OK) return FGO_UNAVAILABLE;
        return FGO_IO_ERROR + 100; }
    return st;
}
static fgo_status make_restore_new(void *u, uint64_t e, char *id) {
    job *j = u; fgo_status st = fgo_profile_restore_new(j->root, j->a, j->b, j->label, e, j->now, id);
    if (st == FGO_UNAVAILABLE) { char probe[FGO_PROFILE_ID_BYTES]; fgo_profile_info info;
        snprintf(probe, sizeof probe, "m-%012llx", (unsigned long long)(e & UINT64_C(0xffffffffffff)));
        if (fgo_profile_inspect(j->root, probe, &info) == FGO_OK) return FGO_UNAVAILABLE;
        return FGO_IO_ERROR + 100; }
    return st;
}

int main(int argc, char **argv) {
    char root[FGO_PROFILE_PATH_BYTES], id[FGO_PROFILE_ID_BYTES] = ""; const char *cmd; fgo_status st; const uint64_t now = (uint64_t)time(NULL);
    if (argc < 3) return usage();
    cmd = argv[1];
    if (!absolute(argv[2], root)) { fprintf(stderr, "bad profiles root \"%s\"\n", argv[2]); return 2; }

    if (!strcmp(cmd, "list") && argc == 3) {
        static fgo_profile_info slots[256]; uint32_t count = 0;
        if ((st = fgo_profile_list(root, slots, 256, &count)) != FGO_OK) return refused(st, "list");
        for (uint32_t i = 0; i < count && i < 256; ++i) print_info(&slots[i]);
        return 0;
    }
    if (!strcmp(cmd, "inspect") && argc == 4) {
        fgo_profile_info info;
        if ((st = fgo_profile_inspect(root, argv[3], &info)) != FGO_OK) return refused(st, "inspect");
        print_info(&info);
        return info.state == FGO_PROFILE_DAMAGED ? 1 : 0;
    }
    if (!strcmp(cmd, "path") && argc == 4) {
        char dir[FGO_PROFILE_PATH_BYTES]; fgo_profile_info info;
        if ((st = fgo_profile_inspect(root, argv[3], &info)) != FGO_OK || (st = fgo_profile_dir(root, argv[3], dir)) != FGO_OK) return refused(st, "path");
        printf("%s\n", dir);
        return 0;
    }
    if (!strcmp(cmd, "create") && (argc == 3 || argc == 4)) {
        job j = { root, NULL, NULL, argc == 4 ? argv[3] : "", now };
        if ((st = with_new_id(make_create, &j, id)) != FGO_OK) return refused(st, "create");
        printf("%s\n", id);
        return 0;
    }
    if (!strcmp(cmd, "label") && argc == 5) {
        if ((st = fgo_profile_set_label(root, argv[3], argv[4])) != FGO_OK) return refused(st, "label");
        return 0;
    }
    if (!strcmp(cmd, "backup") && (argc == 4 || argc == 5)) {
        char name[FGO_PROFILE_BACKUP_BYTES]; fgo_profile_info info;
        if (fgo_profile_inspect(root, argv[3], &info) == FGO_OK && info.in_use) { fprintf(stderr, "backup: slot %s is in use by a running game\n", argv[3]); return 3; }
        if ((st = fgo_profile_backup(root, argv[3], argc == 5 ? argv[4] : NULL, now, name)) != FGO_OK) return refused(st, "backup");
        printf("%s\n", name);
        return 0;
    }
    if (!strcmp(cmd, "autobackup") && argc == 4) {
        char name[FGO_PROFILE_BACKUP_BYTES];
        st = fgo_profile_backup_changed(root, argv[3], "auto", now, name);
        if (st == FGO_UNAVAILABLE) { fgo_profile_info info; if (fgo_profile_inspect(root, argv[3], &info) == FGO_OK && info.in_use) { fprintf(stderr, "autobackup: slot %s is in use by a running game\n", argv[3]); return 3; }
            if (fgo_profile_inspect(root, argv[3], &info) == FGO_OK && info.state == FGO_PROFILE_EMPTY) { printf("empty\n"); return 0; } }
        if (st != FGO_OK) return refused(st, "autobackup");
        printf("%s\n", name[0] ? name : "unchanged");
        return 0;
    }
    if (!strcmp(cmd, "backups") && argc == 4) {
        static char names[512][FGO_PROFILE_BACKUP_BYTES]; uint32_t count = 0;
        if ((st = fgo_profile_backup_list(root, argv[3], names, 512, &count)) != FGO_OK) return refused(st, "backups");
        for (uint32_t i = 0; i < count && i < 512; ++i) printf("%s\n", names[i]);
        return 0;
    }
    if (!strcmp(cmd, "restore") && argc == 5) {
        char safety[FGO_PROFILE_BACKUP_BYTES]; fgo_profile_info info;
        if (fgo_profile_inspect(root, argv[3], &info) == FGO_OK && info.in_use) { fprintf(stderr, "restore: slot %s is in use by a running game\n", argv[3]); return 3; }
        st = fgo_profile_restore(root, argv[3], argv[4], now, safety);
        if (safety[0]) printf("previous save kept as backup %s\n", safety);
        if (st != FGO_OK) return refused(st, "restore");
        printf("restored %s from %s\n", argv[3], argv[4]);
        return 0;
    }
    if (!strcmp(cmd, "restore-new") && (argc == 5 || argc == 6)) {
        job j = { root, argv[3], argv[4], argc == 6 ? argv[5] : "", now };
        if ((st = with_new_id(make_restore_new, &j, id)) != FGO_OK) return refused(st > FGO_IO_ERROR ? FGO_UNAVAILABLE : st, "restore-new");
        printf("%s\n", id);
        return 0;
    }
    if (!strcmp(cmd, "import") && (argc == 4 || argc == 5)) {
        char session[FGO_PROFILE_PATH_BYTES], state[FGO_PROFILE_PATH_BYTES]; job j = { root, state, NULL, argc == 5 ? argv[4] : "", now };
        if (!absolute(argv[3], session) || snprintf(state, sizeof state, "%s/state", session) >= (int)sizeof state) { fprintf(stderr, "bad session directory\n"); return 2; }
        if ((st = with_new_id(make_import, &j, id)) != FGO_OK) {
            if (st > FGO_IO_ERROR) { fprintf(stderr, "import: \"%s\" holds no registered Master (nothing was created)\n", session); return 1; }
            return refused(st, "import");
        }
        printf("%s\n", id);
        return 0;
    }
    return usage();
}
