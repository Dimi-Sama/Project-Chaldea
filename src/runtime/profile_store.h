#ifndef FGO_PROFILE_STORE_H
#define FGO_PROFILE_STORE_H
#include "arcade_storage.h"
#include "local_master.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Local Master profiles of a PC installation (host side; no guest address, no pointer into the game).

   One directory per Master below a profiles root:

       <root>/<id>/profile.meta                         launcher-side label and creation time (never read by the game)
       <root>/<id>/save/arcade/master/blob.<key>.<n>.fgs  the Master's records in the two-generation durable codec
                                                         (arcade_storage.h): master.local, profile.local, issue.local
       <root>/<id>/backups/<name>/arcade/master/...     verified copies of those records
       <root>/<id>/lock                                 held by the one process that may write the save

   <id> is the stable identity of a slot: lower-case letters, digits and hyphens, chosen once at creation and never
   derived from the Master's name, so two Masters with the same name are two slots. The label is launcher-side text and
   can be changed; the name the game shows is the one the original registration stored in master.local and is only read.

   The game is the authority on what a save contains. Nothing here writes a Master record of its own making: records are
   only copied, whole and verified, between stores (backup, restore, import), and a new slot is empty until the original
   game registers a Master in it. Every copy is read back and compared before it counts; a failed operation leaves the
   destination as it was or removes what it created. Damaged records are reported, never repaired and never overwritten.

   Writers are exclusive: the running game holds the slot's lock for its whole life; backup, restore and import take it
   for their duration and fail with FGO_UNAVAILABLE while another process holds it. */

enum {
    FGO_PROFILE_ID_BYTES = 32,       /* including the NUL */
    FGO_PROFILE_LABEL_BYTES = 96,    /* UTF-8 including the NUL */
    FGO_PROFILE_BACKUP_BYTES = 48,   /* backup directory name including the NUL */
    FGO_PROFILE_PATH_BYTES = 4096
};

typedef enum {
    FGO_PROFILE_EMPTY = 0,           /* no Master record: the game will run its new-player registration */
    FGO_PROFILE_PROVISIONAL = 1,     /* name and gender stored, registration not finished */
    FGO_PROFILE_REGISTERED = 2,
    FGO_PROFILE_DAMAGED = 3          /* a record does not verify, or the records contradict each other */
} fgo_profile_state;

typedef struct {
    char id[FGO_PROFILE_ID_BYTES];
    char label[FGO_PROFILE_LABEL_BYTES];              /* "" when no label was set */
    uint64_t created_unix;                            /* 0 when unknown */
    fgo_profile_state state;
    char master_name[FGO_LOCAL_MASTER_NAME_BYTES + 1]; /* the game's own Master name; "" unless PROVISIONAL / REGISTERED */
    uint8_t gender;
    uint16_t card_count;                              /* cards the Master owns */
    uint16_t issued_count;                            /* cards whose digital issue is recorded (local_issue.h) */
    uint32_t recovered_records;                       /* records read from their older generation (an interrupted write) */
    uint8_t in_use;                                   /* a process holds the lock */
    char problem[128];                                /* why the slot is DAMAGED; "" otherwise */
    uint64_t last_played_unix;                        /* start of the newest session the PC front end recorded; 0 = none recorded */
    uint64_t play_seconds;                            /* wall-clock time of the sessions the PC front end recorded (not game time) */
} fgo_profile_info;

/* 1 for 1..31 characters of [a-z0-9-] that do not start or end with a hyphen. */
int fgo_profile_id_valid(const char *id);
/* 1 for well-formed UTF-8 without control characters that fits; "" is valid (no label). */
int fgo_profile_label_valid(const char *label);
/* <root>/<id>. root must be an absolute path; FGO_INVALID for a bad id or root (nothing is created). */
fgo_status fgo_profile_dir(const char *root, const char *id, char out[FGO_PROFILE_PATH_BYTES]);

/* Slots below root, oldest first (creation time, then id). Directories whose name is not a valid id are not slots and
   are ignored. *count is the number of slots found (it can exceed capacity; then only capacity were written).
   A root that does not exist has no slots (FGO_OK, *count = 0). */
fgo_status fgo_profile_list(const char *root, fgo_profile_info *out, uint32_t capacity, uint32_t *count);
/* One slot. FGO_UNAVAILABLE if it does not exist. A damaged slot is FGO_OK with state DAMAGED and a problem text. */
fgo_status fgo_profile_inspect(const char *root, const char *id, fgo_profile_info *out);

/* A new, empty slot. The id is "m-" and twelve hexadecimal digits of `entropy` (the caller's random number; never a
   machine identity). FGO_UNAVAILABLE if that id exists already (try another number); nothing is created then. */
fgo_status fgo_profile_create(const char *root, const char *label, uint64_t entropy, uint64_t now_unix, char id_out[FGO_PROFILE_ID_BYTES]);
/* Launcher-side label only. The Master's name in the save is not touched. */
fgo_status fgo_profile_set_label(const char *root, const char *id, const char *label);
/* profile.meta session bookkeeping of the PC front end (never read by the game): the newest session started at
   `started_unix` and `seconds` more of play time are added to the slot's total. Only profile.meta is rewritten. */
fgo_status fgo_profile_note_session(const char *root, const char *id, uint64_t started_unix, uint64_t seconds);
/* "Delete" of the PC front end, recoverable: the whole slot directory is moved to <root>/.deleted/<id>-<UTC stamp>
   (that directory name in name_out), which fgo_profile_list never lists ("." is not an id character). Nothing is erased;
   moving the directory back restores the slot. FGO_UNAVAILABLE: no such slot, or a process holds its lock. */
fgo_status fgo_profile_archive(const char *root, const char *id, uint64_t now_unix, char name_out[FGO_PROFILE_PATH_BYTES]);

/* A verified copy of the slot's records in <id>/backups/<name>, name = UTC "YYYYMMDD-HHMMSS" (+ "-<tag>" when a tag of
   [a-z0-9] is given, + "-2", "-3" ... when taken). An empty slot has nothing to back up (FGO_UNAVAILABLE); a damaged
   slot is not backed up through the codec (FGO_INVALID): keep its files by hand. */
fgo_status fgo_profile_backup(const char *root, const char *id, const char *tag, uint64_t now_unix, char name_out[FGO_PROFILE_BACKUP_BYTES]);
/* The same, but only when the slot's records differ from its newest backup (the launcher's backup before a session).
   Unchanged: FGO_OK with name_out "" and nothing written. Backups are never deleted by this module. */
fgo_status fgo_profile_backup_changed(const char *root, const char *id, const char *tag, uint64_t now_unix, char name_out[FGO_PROFILE_BACKUP_BYTES]);
/* Backup names, oldest first. */
fgo_status fgo_profile_backup_list(const char *root, const char *id, char (*names)[FGO_PROFILE_BACKUP_BYTES], uint32_t capacity, uint32_t *count);
/* Replaces the slot's records by a backup's. The backup must hold a Master that verifies. The slot's current records
   are backed up first (tag "prerestore", name in safety_out; "" if the slot was empty). A DAMAGED slot is never a
   destination (FGO_INVALID, nothing written): its files stay as they are for inspection, and the backup is restored
   into a new slot with fgo_profile_restore_new. After the copy the slot is read back and must equal the backup; if it
   does not, the status says so and the safety backup names what to restore. */
fgo_status fgo_profile_restore(const char *root, const char *id, const char *backup, uint64_t now_unix,
                               char safety_out[FGO_PROFILE_BACKUP_BYTES]);
/* A NEW slot holding the records of one of slot `id`'s backups (the way back from a damaged slot). Slot `id` is only
   read. On any failure the new slot is removed. */
fgo_status fgo_profile_restore_new(const char *root, const char *id, const char *backup, const char *label, uint64_t entropy,
                                   uint64_t now_unix, char id_out[FGO_PROFILE_ID_BYTES]);

/* Imports the Master of a developer session (a run directory's state directory: <run>/state, records in the "cabinet"
   store of that run) into a NEW slot; an existing slot is never a destination. The source is only read. The new slot is
   verified against the source before the function returns; on any failure the new slot is removed and nothing else
   changed. FGO_UNAVAILABLE: the source holds no registered Master, or the generated id exists already. */
fgo_status fgo_profile_import(const char *root, const char *source_state_dir, const char *label, uint64_t entropy, uint64_t now_unix,
                              char id_out[FGO_PROFILE_ID_BYTES]);

/* The slot's writer lock. FGO_UNAVAILABLE while another process (or another lock object in this one) holds it. The
   operating system releases it if the holder dies. */
typedef struct fgo_profile_lock fgo_profile_lock;
fgo_status fgo_profile_lock_acquire(const char *profile_dir, fgo_profile_lock **out);
void fgo_profile_lock_release(fgo_profile_lock *);

/* The slot's record store for a running game: the same two-generation codec the developer sessions use, rooted in the
   slot. The directory must exist (a slot is created by fgo_profile_create or fgo_profile_import, not by the game).
   Destroy with fgo_profile_storage_close after everything that borrowed `out`. */
typedef struct fgo_profile_storage fgo_profile_storage;
fgo_status fgo_profile_storage_open(const char *profile_dir, fgo_profile_storage **owner, fgo_arcade_storage *out);
fgo_status fgo_profile_storage_stats(fgo_profile_storage *, fgo_arcade_durable_stats *out);
void fgo_profile_storage_close(fgo_profile_storage *);

#ifdef __cplusplus
}
#endif
#endif
