#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#define _CRT_SECURE_NO_WARNINGS
#include "profile_store.h"
#include "local_issue.h"
#include "local_summon.h"
#include "card_pool.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"profile_store check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

/* A developer session's store, as experiments/real-boot/whole_main.c builds it: namespace "cabinet" below <run>/state. */
typedef struct { char base[FGO_PROFILE_PATH_BYTES]; } session;
static fgo_status session_read(void *u, const char *relative, void *out, uint64_t cap, uint64_t *bytes) {
    char path[FGO_PROFILE_PATH_BYTES]; snprintf(path, sizeof path, "%s/%s", ((session *)u)->base, relative);
    return fgo_host_save_read(path, out, cap, bytes);
}
static fgo_status session_replace(void *u, const char *relative, const void *data, uint64_t bytes) {
    char path[FGO_PROFILE_PATH_BYTES]; snprintf(path, sizeof path, "%s/%s", ((session *)u)->base, relative);
    return fgo_host_save_replace(path, data, bytes);
}
static const char NAME[] = "\xe3\x82\xb7\xe3\x82\xad";   /* the same Master name in every slot */

/* Registers a Master with one card in a store, through the owned codecs only (what the game's accepted summon does). */
static fgo_status register_master(const fgo_arcade_storage *s, uint32_t seed, fgo_master_card *card) {
    int kept = 0; fgo_status st = fgo_local_master_save_provisional(s, NAME, 0, &kept);
    if (st != FGO_OK) return st;
    if ((st = fgo_summon_starter(seed, 1, card)) != FGO_OK) return st;
    return fgo_local_master_register(s, card, 1, &kept);
}
static long file_size(const char *path) { FILE *f = fopen(path, "rb"); long n; if (!f) return -1; fseek(f, 0, SEEK_END); n = ftell(f); fclose(f); return n; }
static int flip(const char *path, long at) { FILE *f = fopen(path, "r+b"); int c; if (!f) return 0; fseek(f, at, SEEK_SET); c = fgetc(f); fseek(f, at, SEEK_SET); fputc(c ^ 0x5a, f); fclose(f); return 1; }
static int truncate_to(const char *path, long bytes) {
    char *data; FILE *f = fopen(path, "rb"); if (!f) return 0;
    data = malloc((size_t)bytes + 1); if (fread(data, 1, (size_t)bytes, f) != (size_t)bytes) { fclose(f); free(data); return 0; } fclose(f);
    f = fopen(path, "wb"); if (!f) { free(data); return 0; } fwrite(data, 1, (size_t)bytes, f); fclose(f); free(data); return 1;
}

int main(int argc, char **argv) {
    if (test_card_pool(fgo_summon_catalog_set) != FGO_OK) return 2;
    unsigned checks = 0;
    char root[FGO_PROFILE_PATH_BYTES], path[FGO_PROFILE_PATH_BYTES], other[FGO_PROFILE_PATH_BYTES];
    char a[FGO_PROFILE_ID_BYTES], b[FGO_PROFILE_ID_BYTES], c[FGO_PROFILE_ID_BYTES], d[FGO_PROFILE_ID_BYTES];
    char name1[FGO_PROFILE_BACKUP_BYTES], name2[FGO_PROFILE_BACKUP_BYTES], safety[FGO_PROFILE_BACKUP_BYTES], names[8][FGO_PROFILE_BACKUP_BYTES];
    static fgo_profile_info info, list[8]; uint32_t count = 99;
    fgo_profile_storage *sa = NULL, *sb = NULL; fgo_arcade_storage ta, tb; fgo_profile_lock *lock = NULL, *lock2 = NULL;
    fgo_master_card card_a, card_b, extra = {6, 0}; static fgo_local_master m; fgo_issue_outcome outcome;
    const uint64_t now = UINT64_C(1791849600);   /* 2026-10-13 00:00:00 UTC */
    if (argc != 2) { fprintf(stderr, "usage: profile_store_tests <absolute scratch directory>\n"); return 2; }
    snprintf(root, sizeof root, "%s/run-%lld-%d/profiles", argv[1], (long long)time(NULL), (int)getpid());

    /* ids and labels */
    CHECK(fgo_profile_id_valid("m-0123456789ab") && fgo_profile_id_valid("a") && fgo_profile_id_valid("main-2"));
    CHECK(!fgo_profile_id_valid("") && !fgo_profile_id_valid(NULL) && !fgo_profile_id_valid("-a") && !fgo_profile_id_valid("a-"));
    CHECK(!fgo_profile_id_valid("A") && !fgo_profile_id_valid("a b") && !fgo_profile_id_valid("a.b") && !fgo_profile_id_valid(".."));
    CHECK(!fgo_profile_id_valid("a/b") && !fgo_profile_id_valid("a\\b") && !fgo_profile_id_valid("c:") && !fgo_profile_id_valid("0123456789012345678901234567890x"));
    CHECK(fgo_profile_label_valid("") && fgo_profile_label_valid("Main save") && fgo_profile_label_valid(NAME));
    CHECK(!fgo_profile_label_valid(NULL) && !fgo_profile_label_valid("a\nb") && !fgo_profile_label_valid("\xff") && !fgo_profile_label_valid("\xe3\x82"));

    /* paths: a slot is named by id only; nothing outside the root can be addressed */
    CHECK(fgo_profile_dir(root, "m-1", path) == FGO_OK && strlen(path) == strlen(root) + 4);
    CHECK(fgo_profile_dir(root, "..", path) == FGO_INVALID && fgo_profile_dir(root, "../x", path) == FGO_INVALID && fgo_profile_dir(root, "a/b", path) == FGO_INVALID);
    CHECK(fgo_profile_dir("profiles", "m-1", path) == FGO_INVALID);                     /* a relative root */
    snprintf(other, sizeof other, "%s/../elsewhere", root);
    CHECK(fgo_profile_dir(other, "m-1", path) == FGO_INVALID);                          /* a root with a dot component */
    CHECK(fgo_profile_inspect(root, "..", &info) == FGO_INVALID && fgo_profile_inspect(root, "m-1/../m-2", &info) == FGO_INVALID);
    CHECK(fgo_profile_backup(root, "../m-1", NULL, now, name1) == FGO_INVALID && fgo_profile_restore(root, "m-1", "../x", now, safety) == FGO_INVALID);
    CHECK(fgo_profile_set_label(root, "..", "x") == FGO_INVALID);

    /* a root that does not exist has no slots; a slot that does not exist is unavailable */
    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 0);
    CHECK(fgo_profile_inspect(root, "m-000000000001", &info) == FGO_UNAVAILABLE);
    CHECK(fgo_profile_storage_open(path, &sa, &ta) == FGO_UNAVAILABLE && sa == NULL);  /* the game never creates a slot */

    /* two new slots with the same label: two ids; an id is never reused */
    CHECK(fgo_profile_create(root, "Shiki", UINT64_C(0x1111aaaabbbb), now, a) == FGO_OK && !strcmp(a, "m-1111aaaabbbb"));
    CHECK(fgo_profile_create(root, "Shiki", UINT64_C(0x2222aaaabbbb), now + 5, b) == FGO_OK && strcmp(a, b));
    CHECK(fgo_profile_create(root, "Shiki", UINT64_C(0x1111aaaabbbb), now, c) == FGO_UNAVAILABLE);
    CHECK(fgo_profile_create(root, "bad\nlabel", 3, now, c) == FGO_INVALID);
    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 2 && !strcmp(list[0].id, a) && !strcmp(list[1].id, b));
    CHECK(list[0].state == FGO_PROFILE_EMPTY && !strcmp(list[0].label, "Shiki") && list[0].created_unix == now && !list[0].in_use && !list[0].problem[0]);
    CHECK(fgo_profile_backup(root, a, NULL, now, name1) == FGO_UNAVAILABLE && !name1[0]);   /* nothing to back up */
    /* a directory that is not a slot is ignored */
    snprintf(path, sizeof path, "%s/Not A Slot", root); CHECK(fgo_host_directory(path, 1) == FGO_OK);
    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 2);
    CHECK(fgo_profile_list(root, list, 1, &count) == FGO_OK && count == 2);            /* more slots than capacity: counted */

    /* the game registers a Master in slot a and another one, same name, in slot b */
    CHECK(fgo_profile_dir(root, a, path) == FGO_OK && fgo_profile_storage_open(path, &sa, &ta) == FGO_OK);
    CHECK(fgo_profile_dir(root, b, other) == FGO_OK && fgo_profile_storage_open(other, &sb, &tb) == FGO_OK);
    { int kept; CHECK(fgo_local_master_save_provisional(&ta, NAME, 1, &kept) == FGO_OK); }
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.state == FGO_PROFILE_PROVISIONAL && !strcmp(info.master_name, NAME) && info.gender == 1 && info.card_count == 0);
    CHECK(register_master(&ta, 11, &card_a) == FGO_OK && register_master(&tb, 12345, &card_b) == FGO_OK && card_a.word0 != card_b.word0);
    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 2);
    CHECK(list[0].state == FGO_PROFILE_REGISTERED && list[1].state == FGO_PROFILE_REGISTERED && !strcmp(list[0].master_name, list[1].master_name));
    CHECK(strcmp(list[0].id, list[1].id) && list[0].card_count == 1 && list[1].card_count == 1 && list[0].issued_count == 0);
    /* the label is launcher-side: changing it leaves the Master's name alone */
    CHECK(fgo_profile_set_label(root, a, "First") == FGO_OK && fgo_profile_inspect(root, a, &info) == FGO_OK && !strcmp(info.label, "First") && !strcmp(info.master_name, NAME) && info.created_unix == now);
    CHECK(fgo_profile_set_label(root, a, "a\tb") == FGO_INVALID && fgo_profile_set_label(root, "m-00000000ffff", "x") == FGO_UNAVAILABLE);

    /* isolation: an issue and a new card in slot a change nothing in slot b */
    CHECK(fgo_local_issue_confirm(&ta, &card_a, &outcome) == FGO_OK && outcome == FGO_ISSUE_RECORDED);
    CHECK(fgo_local_issue_confirm(&tb, &card_a, &outcome) == FGO_UNAVAILABLE && outcome == FGO_ISSUE_NOT_OWNED);
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.issued_count == 1 && info.card_count == 1);
    CHECK(fgo_profile_inspect(root, b, &info) == FGO_OK && info.issued_count == 0 && info.card_count == 1);
    CHECK(fgo_local_master_load(&tb, &m) == FGO_OK && m.cards[0].word0 == card_b.word0);

    /* one writer per slot */
    CHECK(fgo_profile_lock_acquire(path, &lock) == FGO_OK);
    CHECK(fgo_profile_lock_acquire(path, &lock2) == FGO_UNAVAILABLE && lock2 == NULL);
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.in_use == 1 && info.state == FGO_PROFILE_REGISTERED);
    CHECK(fgo_profile_inspect(root, b, &info) == FGO_OK && info.in_use == 0);
    CHECK(fgo_profile_backup(root, a, NULL, now, name1) == FGO_UNAVAILABLE && fgo_profile_restore(root, a, "20261013-000000", now, safety) == FGO_UNAVAILABLE);
    CHECK(fgo_profile_lock_acquire(other, &lock2) == FGO_OK); fgo_profile_lock_release(lock2); lock2 = NULL;   /* another slot is free */
#ifndef _WIN32
    {
        char lock_path[FGO_PROFILE_PATH_BYTES]; struct stat opened, current;
        snprintf(lock_path, sizeof lock_path, "%s/lock", path);
        /* This waiter opens the current inode while another lock object still holds it. There are no sleeps or races:
           after release it takes the flock through that same descriptor, and a fresh pathname opener must refuse. */
        int waiter = open(lock_path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        CHECK(waiter >= 0 && fstat(waiter, &opened) == 0 && S_ISREG(opened.st_mode));
        CHECK(flock(waiter, LOCK_EX | LOCK_NB) != 0 && (errno == EWOULDBLOCK || errno == EAGAIN));
        fgo_profile_lock_release(lock); lock = NULL;
        CHECK(lstat(lock_path, &current) == 0 && opened.st_dev == current.st_dev && opened.st_ino == current.st_ino);
        CHECK(flock(waiter, LOCK_EX | LOCK_NB) == 0);
        CHECK(fgo_profile_lock_acquire(path, &lock) == FGO_UNAVAILABLE && lock == NULL);
        CHECK(lstat(lock_path, &current) == 0 && opened.st_dev == current.st_dev && opened.st_ino == current.st_ino);
        CHECK(close(waiter) == 0);
    }
#else
    fgo_profile_lock_release(lock); lock = NULL;
#endif
    CHECK(fgo_profile_lock_acquire(path, &lock) == FGO_OK); fgo_profile_lock_release(lock); lock = NULL;
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.in_use == 0);
    snprintf(other, sizeof other, "%s/m-00000000ffff", root);
    CHECK(fgo_profile_lock_acquire(other, &lock2) == FGO_INVALID && lock2 == NULL);     /* not a slot */

#ifndef _WIN32
    {
        char fixture[FGO_PROFILE_PATH_BYTES], lock_path[FGO_PROFILE_PATH_BYTES], target[FGO_PROFILE_PATH_BYTES];
        char sentinel[16] = {0}; uint64_t bytes = 0; fgo_host_io_error error; struct stat info;
        snprintf(fixture, sizeof fixture, "%s/Not A Lock Slot", root);
        snprintf(lock_path, sizeof lock_path, "%s/lock", fixture);
        snprintf(target, sizeof target, "%s/target", fixture);
        CHECK(fgo_host_directory(fixture, 1) == FGO_OK);
        CHECK(fgo_host_save_replace(target, "unchanged", 9) == FGO_OK && symlink(target, lock_path) == 0);
        CHECK(fgo_profile_lock_acquire(fixture, &lock) == FGO_IO_ERROR && lock == NULL);
        fgo_host_io_error_get(&error);
        CHECK(error.native_error == ELOOP && !strcmp(error.operation, "open-profile-lock"));
        CHECK(lstat(lock_path, &info) == 0 && S_ISLNK(info.st_mode));
        CHECK(fgo_host_read(target, sentinel, sizeof sentinel, &bytes) == FGO_OK && bytes == 9 && !memcmp(sentinel, "unchanged", 9));
        CHECK(unlink(lock_path) == 0);
        if (geteuid() != 0) {
            uint32_t denied_count = 99;
            CHECK(chmod(fixture, 0100) == 0); /* searchable, so validation succeeds; listing itself is denied */
            fgo_status status = fgo_profile_list(fixture, list, 8, &denied_count);
            fgo_host_io_error_get(&error);
            int restored = chmod(fixture, 0700) == 0;
            CHECK(restored && status == FGO_IO_ERROR && denied_count == 0);
            CHECK(error.native_error == EACCES && !strcmp(error.operation, "opendir-profiles"));
        }
    }
#endif

    /* backup, a later change, a second backup in the same second, restore of the first */
    CHECK(fgo_profile_backup(root, a, NULL, now, name1) == FGO_OK && !strcmp(name1, "20261013-000000"));
    CHECK(fgo_local_master_load(&ta, &m) == FGO_OK && fgo_local_master_add_cards(&m, &extra, 1) == FGO_OK && fgo_local_master_save(&ta, &m) == FGO_OK);
    CHECK(fgo_local_issue_confirm(&ta, &extra, &outcome) == FGO_OK && outcome == FGO_ISSUE_RECORDED);
    CHECK(fgo_profile_backup(root, a, NULL, now, name2) == FGO_OK && !strcmp(name2, "20261013-000000-2"));
    CHECK(fgo_profile_backup(root, a, "Bad Tag", now, safety) == FGO_INVALID);
    /* the backup before a session: only when something changed since the newest backup */
    CHECK(fgo_profile_backup_changed(root, a, "auto", now + 1, safety) == FGO_OK && !safety[0]);
    CHECK(fgo_profile_backup_changed(root, b, "auto", now + 1, safety) == FGO_OK && !strcmp(safety, "20261013-000001-auto"));
    CHECK(fgo_profile_backup_changed(root, b, "auto", now + 2, safety) == FGO_OK && !safety[0]);
    CHECK(fgo_profile_backup_changed(root, "..", "auto", now, safety) == FGO_INVALID && fgo_profile_backup_changed(root, "m-00000000ffff", "auto", now, safety) == FGO_UNAVAILABLE);
    CHECK(fgo_profile_backup_list(root, a, names, 8, &count) == FGO_OK && count == 2 && !strcmp(names[0], name1) && !strcmp(names[1], name2));
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.card_count == 2 && info.issued_count == 2);
    CHECK(fgo_profile_restore(root, a, "20261013-999999", now + 60, safety) == FGO_UNAVAILABLE);   /* no such backup */
    CHECK(fgo_profile_restore(root, a, name1, now + 60, safety) == FGO_OK && !strcmp(safety, "20261013-000100-prerestore"));
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 1 && info.issued_count == 1);
    CHECK(fgo_local_master_load(&ta, &m) == FGO_OK && m.card_count == 1 && m.cards[0].word0 == card_a.word0);
    /* the replaced save was kept: restoring the safety backup brings the two cards back; no old Master is lost */
    CHECK(fgo_profile_backup_list(root, a, names, 8, &count) == FGO_OK && count == 3);
    CHECK(fgo_profile_restore(root, a, safety, now + 120, name2) == FGO_OK && fgo_profile_inspect(root, a, &info) == FGO_OK && info.card_count == 2 && info.issued_count == 2);
    CHECK(fgo_profile_inspect(root, b, &info) == FGO_OK && info.card_count == 1 && info.issued_count == 0);   /* slot b never moved */

    /* a backup whose Master does not verify is never restored: the slot keeps its records */
    snprintf(other, sizeof other, "%s/%s/backups/%s/arcade/master/blob.master.local.0.fgs", root, a, name1);
    CHECK(file_size(other) > 60 && flip(other, file_size(other) - 3));
    CHECK(fgo_profile_restore(root, a, name1, now + 180, safety) == FGO_INVALID && !safety[0]);
    CHECK(fgo_profile_inspect(root, a, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 2);
    CHECK(flip(other, file_size(other) - 3));                                              /* undo */

    /* an interrupted write: the newest generation is torn; the older one is used and the slot reports it */
    { long n0, n1; char g0[FGO_PROFILE_PATH_BYTES], g1[FGO_PROFILE_PATH_BYTES]; fgo_status before;
      snprintf(g0, sizeof g0, "%s/%s/save/arcade/master/blob.master.local.0.fgs", root, b);
      snprintf(g1, sizeof g1, "%s/%s/save/arcade/master/blob.master.local.1.fgs", root, b);
      n0 = file_size(g0); n1 = file_size(g1);
      CHECK(n0 > 0 && n1 > n0);                              /* generation 0: provisional, generation 1: registered */
      CHECK(truncate_to(g1, n1 - 7));
      CHECK(fgo_profile_inspect(root, b, &info) == FGO_OK && info.state == FGO_PROFILE_PROVISIONAL && info.recovered_records >= 1 && info.card_count == 0);
      /* a writer killed before its rename leaves a temporary beside the records: it is never read */
      snprintf(other, sizeof other, "%s.tmp.4242.1", g0); { FILE *f = fopen(other, "wb"); CHECK(f != NULL); fputs("partial", f); fclose(f); }
      CHECK(fgo_profile_inspect(root, b, &info) == FGO_OK && info.state == FGO_PROFILE_PROVISIONAL);
      /* both generations damaged: reported, never overwritten, not backed up through the codec, not a restore target */
      CHECK(flip(g0, n0 - 3));
      CHECK(fgo_profile_inspect(root, b, &info) == FGO_OK && info.state == FGO_PROFILE_DAMAGED && info.problem[0] && !info.master_name[0]);
      before = fgo_local_master_load(&tb, &m); CHECK(before != FGO_OK && before != FGO_UNAVAILABLE);
      { int kept; CHECK(fgo_local_master_save_provisional(&tb, NAME, 0, &kept) != FGO_OK); }
      CHECK(file_size(g0) == n0 && file_size(g1) == n1 - 7);
      CHECK(fgo_profile_backup(root, b, NULL, now, name2) == FGO_INVALID);
      CHECK(fgo_local_issue_confirm(&tb, &card_b, &outcome) != FGO_OK && outcome == FGO_ISSUE_REFUSED);
      CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 2 && list[1].state == FGO_PROFILE_DAMAGED && list[0].state == FGO_PROFILE_REGISTERED); }

    /* a damaged slot is not a restore destination; a backup of another slot becomes a NEW slot */
    CHECK(fgo_profile_backup_list(root, a, names, 8, &count) == FGO_OK && count >= 3);
    CHECK(fgo_profile_restore_new(root, a, name1, "Recovered", UINT64_C(0x3333aaaabbbb), now + 240, c) == FGO_OK && strcmp(c, a) && strcmp(c, b));
    CHECK(fgo_profile_inspect(root, c, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 1 && info.issued_count == 1 && !strcmp(info.label, "Recovered"));
    CHECK(fgo_profile_restore_new(root, a, name1, "Again", UINT64_C(0x3333aaaabbbb), now, d) == FGO_UNAVAILABLE && !d[0]);   /* id taken: nothing replaced */
    CHECK(fgo_profile_inspect(root, c, &info) == FGO_OK && !strcmp(info.label, "Recovered"));
    CHECK(fgo_profile_restore_new(root, a, "20261013-999999", "x", 77, now, d) == FGO_UNAVAILABLE);

    /* import of a developer session: a new slot, verified; the session is only read */
    { static session dev; fgo_arcade_durable_storage *owner = NULL; fgo_arcade_storage ts; fgo_master_card card_d; char state[FGO_PROFILE_PATH_BYTES], g[FGO_PROFILE_PATH_BYTES]; long before;
      snprintf(state, sizeof state, "%s/../session/state", root); CHECK(fgo_profile_import(root, state, "x", 5, now, d) == FGO_INVALID);   /* dot component */
      snprintf(state, sizeof state, "%.*s/session/state", (int)(strlen(root) - strlen("/profiles")), root);
      CHECK(fgo_profile_import(root, state, "Imported", UINT64_C(0x4444aaaabbbb), now + 300, d) == FGO_UNAVAILABLE && !d[0]);   /* no such session */
      strcpy(dev.base, state);
      { fgo_arcade_durable_desc sd = { FGO_ARCADE_DURABLE_VERSION, 1, "cabinet", 0, { FGO_ARCADE_DURABLE_VERSION, &dev, session_read, session_replace } };
        CHECK(fgo_arcade_durable_create(&sd, &owner, &ts) == FGO_OK); }
      { int kept; CHECK(fgo_local_master_save_provisional(&ts, NAME, 0, &kept) == FGO_OK); }
      CHECK(fgo_profile_import(root, state, "Imported", UINT64_C(0x4444aaaabbbb), now + 300, d) == FGO_UNAVAILABLE && !d[0]);   /* not registered yet */
      CHECK(fgo_profile_dir(root, "m-4444aaaabbbb", other) == FGO_OK && fgo_host_directory(other, 0) != FGO_OK);                /* nothing was left behind */
      CHECK(register_master(&ts, 777, &card_d) == FGO_OK);
      snprintf(g, sizeof g, "%s/arcade/cabinet/blob.master.local.0.fgs", state); before = file_size(g);
      CHECK(fgo_profile_import(root, state, "Imported", UINT64_C(0x4444aaaabbbb), now + 300, d) == FGO_OK && !strcmp(d, "m-4444aaaabbbb"));
      CHECK(fgo_profile_inspect(root, d, &info) == FGO_OK && info.state == FGO_PROFILE_REGISTERED && info.card_count == 1 && !strcmp(info.master_name, NAME) && !strcmp(info.label, "Imported"));
      CHECK(file_size(g) == before);
      /* a second import of the same session is a second slot; the first one is untouched */
      CHECK(fgo_profile_import(root, state, "Imported", UINT64_C(0x4444aaaabbbb), now + 300, c) == FGO_UNAVAILABLE);
      CHECK(fgo_profile_import(root, state, "Imported", UINT64_C(0x5555aaaabbbb), now + 301, c) == FGO_OK && strcmp(c, d));
      /* a session whose Master does not verify is not imported and leaves no slot */
      snprintf(g, sizeof g, "%s/arcade/cabinet/blob.master.local.1.fgs", state);
      CHECK(flip(g, file_size(g) - 3));
      snprintf(g, sizeof g, "%s/arcade/cabinet/blob.master.local.0.fgs", state);
      CHECK(flip(g, file_size(g) - 3));
      CHECK(fgo_profile_import(root, state, "Broken", UINT64_C(0x6666aaaabbbb), now + 302, c) == FGO_INVALID && !c[0]);
      CHECK(fgo_profile_dir(root, "m-6666aaaabbbb", other) == FGO_OK && fgo_host_directory(other, 0) != FGO_OK);
      fgo_arcade_durable_destroy(owner); }

    CHECK(fgo_profile_list(root, list, 8, &count) == FGO_OK && count == 5);
    { unsigned registered = 0, damaged = 0, i; for (i = 0; i < count; ++i) { registered += list[i].state == FGO_PROFILE_REGISTERED; damaged += list[i].state == FGO_PROFILE_DAMAGED; }
      CHECK(registered == 4 && damaged == 1); }
    fgo_profile_storage_close(sa); fgo_profile_storage_close(sb);

    /* regression: chapter.local preserved across backup/restore/import; non-card changes trigger only_changed backup;
       restoring an older backup without growth.local/quest.local removes stale newer blobs */
    { char root2[FGO_PROFILE_PATH_BYTES], sid[FGO_PROFILE_ID_BYTES], sdir[FGO_PROFILE_PATH_BYTES], s2[FGO_PROFILE_ID_BYTES];
      char b_base[FGO_PROFILE_BACKUP_BYTES], b_growth[FGO_PROFILE_BACKUP_BYTES], b_quest[FGO_PROFILE_BACKUP_BYTES], b_chap[FGO_PROFILE_BACKUP_BYTES], b_safe[FGO_PROFILE_BACKUP_BYTES];
      fgo_profile_storage *sp = NULL; fgo_arcade_storage tp; fgo_master_card card_r;
      static const uint8_t growth_a[] = { 1, 2, 3, 4 }, quest_a[] = { 5, 6, 7, 8 }, chapter_a[] = { 9, 10, 11, 12 };
      uint8_t buf[64]; uint64_t got = 0;
      snprintf(root2, sizeof root2, "%s/run-%lld-%d/profiles-reg", argv[1], (long long)time(NULL), (int)getpid());
      CHECK(fgo_profile_create(root2, "Reg", UINT64_C(0x7777aaaabbbb), now, sid) == FGO_OK);
      CHECK(fgo_profile_dir(root2, sid, sdir) == FGO_OK && fgo_profile_storage_open(sdir, &sp, &tp) == FGO_OK);
      CHECK(register_master(&tp, 42, &card_r) == FGO_OK);
      CHECK(fgo_profile_backup(root2, sid, "base", now, b_base) == FGO_OK && b_base[0]);
      CHECK(fgo_profile_backup_changed(root2, sid, "auto", now + 1, b_safe) == FGO_OK && !b_safe[0]);

      /* growth.local change triggers backup_changed */
      CHECK(tp.write(tp.user, "growth.local", growth_a, sizeof growth_a) == FGO_OK);
      CHECK(fgo_profile_backup_changed(root2, sid, "growth", now + 2, b_growth) == FGO_OK && b_growth[0]);
      CHECK(fgo_profile_backup_changed(root2, sid, "auto", now + 3, b_safe) == FGO_OK && !b_safe[0]);

      /* quest.local change triggers backup_changed */
      CHECK(tp.write(tp.user, "quest.local", quest_a, sizeof quest_a) == FGO_OK);
      CHECK(fgo_profile_backup_changed(root2, sid, "quest", now + 4, b_quest) == FGO_OK && b_quest[0]);
      CHECK(fgo_profile_backup_changed(root2, sid, "auto", now + 5, b_safe) == FGO_OK && !b_safe[0]);

      /* chapter.local change triggers backup_changed and survives restore */
      CHECK(tp.write(tp.user, "chapter.local", chapter_a, sizeof chapter_a) == FGO_OK);
      CHECK(fgo_profile_backup_changed(root2, sid, "chap", now + 6, b_chap) == FGO_OK && b_chap[0]);
      CHECK(fgo_profile_backup_changed(root2, sid, "auto", now + 7, b_safe) == FGO_OK && !b_safe[0]);

      /* restoring base backup without growth/quest/chapter removes those stale blobs */
      CHECK(fgo_profile_restore(root2, sid, b_base, now + 8, b_safe) == FGO_OK && b_safe[0]);
      CHECK(tp.read(tp.user, "growth.local", buf, sizeof buf, &got) == FGO_UNAVAILABLE);
      CHECK(tp.read(tp.user, "quest.local", buf, sizeof buf, &got) == FGO_UNAVAILABLE);
      CHECK(tp.read(tp.user, "chapter.local", buf, sizeof buf, &got) == FGO_UNAVAILABLE);

      /* restoring chap backup brings growth/quest/chapter back */
      CHECK(fgo_profile_restore(root2, sid, b_chap, now + 9, b_safe) == FGO_OK && b_safe[0]);
      CHECK(tp.read(tp.user, "growth.local", buf, sizeof buf, &got) == FGO_OK && got == sizeof growth_a && !memcmp(buf, growth_a, sizeof growth_a));
      CHECK(tp.read(tp.user, "quest.local", buf, sizeof buf, &got) == FGO_OK && got == sizeof quest_a && !memcmp(buf, quest_a, sizeof quest_a));
      CHECK(tp.read(tp.user, "chapter.local", buf, sizeof buf, &got) == FGO_OK && got == sizeof chapter_a && !memcmp(buf, chapter_a, sizeof chapter_a));
      fgo_profile_storage_close(sp); sp = NULL;

      /* import preserves chapter.local */
      { static session dev2; fgo_arcade_durable_storage *owner2 = NULL; fgo_arcade_storage ts2; fgo_master_card card_i; char state2[FGO_PROFILE_PATH_BYTES];
        snprintf(state2, sizeof state2, "%.*s/session-reg/state", (int)(strlen(root2) - strlen("/profiles-reg")), root2);
        strcpy(dev2.base, state2);
        { fgo_arcade_durable_desc sd2 = { FGO_ARCADE_DURABLE_VERSION, 1, "cabinet", 0, { FGO_ARCADE_DURABLE_VERSION, &dev2, session_read, session_replace } };
          CHECK(fgo_arcade_durable_create(&sd2, &owner2, &ts2) == FGO_OK); }
        CHECK(register_master(&ts2, 99, &card_i) == FGO_OK);
        CHECK(ts2.write(ts2.user, "chapter.local", chapter_a, sizeof chapter_a) == FGO_OK);
        CHECK(fgo_profile_import(root2, state2, "ImpChap", UINT64_C(0x8888aaaabbbb), now + 10, s2) == FGO_OK);
        CHECK(fgo_profile_dir(root2, s2, sdir) == FGO_OK && fgo_profile_storage_open(sdir, &sp, &tp) == FGO_OK);
        CHECK(tp.read(tp.user, "chapter.local", buf, sizeof buf, &got) == FGO_OK && got == sizeof chapter_a && !memcmp(buf, chapter_a, sizeof chapter_a));
        fgo_profile_storage_close(sp);
        fgo_arcade_durable_destroy(owner2); } }
    printf("profile_store checks passed: %u (scratch %s)\n", checks, root);
    return 0;
}
