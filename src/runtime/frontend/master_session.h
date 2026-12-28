#ifndef FGO_MASTER_SESSION_H
#define FGO_MASTER_SESSION_H
#include "profile_store.h"
#include "local_profile.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Master session service of the PC front end (host side, platform neutral, no guest address).

   Before the PC front end, the Master slot was chosen by a launcher before the game process started, and bound for the
   whole process (experiments/real-boot/whole_main.c: the slot's lock, its save store and the virtual card reader's
   identity). This service makes the binding a session: the game process starts with NO Master; when the player chooses
   one in the front end's menu, the slot is bound; when the original game ends that player's session (it returns to its
   attract mode, as a cabinet does between two players), the slot is released and another one can be chosen.

   What a bind does, in this order (any failure undoes the earlier steps):
     1. takes the slot's writer lock (another game process holding it: FGO_UNAVAILABLE);
     2. makes a verified backup of the slot when its records changed since its newest backup (tag "session", the same
        rule as the launcher's backup before a session);
     3. opens the slot's save store; the forwarding store this service hands to the game now reaches it;
     4. opens (or, for a new slot, creates) the slot's local profile identity and gives it to the virtual card reader,
        which presents it at the game's own card-read step;
     5. records the session start in profile.meta (last played).
   An unbind gives the reader no identity, adds the session's wall-clock time to profile.meta, closes the store and
   releases the lock. Nothing here writes a Master record: the records are written by the game's own flow, as before.

   Not thread safe: the owner (the guest's main thread) serialises every call, and calls the reader under whatever lock
   it uses for the reader's other callers. */
typedef struct fgo_master_session fgo_master_session;

enum { FGO_MASTER_SESSION_VERSION = 1 };
typedef struct {
    uint32_t interface_version;          /* FGO_MASTER_SESSION_VERSION */
    const char *profiles_root;           /* absolute; copied */
    fgo_local_reader *reader;            /* borrowed, created unbound (fgo_local_reader_create_unbound) */
    uint64_t (*entropy)(void *user);     /* new slot ids and new local profile identities; never a machine identity */
    void *entropy_user;
} fgo_master_session_desc;

/* `storage_out` is the forwarding store the game is given for the Master's records: it reaches the bound slot's store,
   and answers FGO_UNAVAILABLE for every read and write while no slot is bound. It stays valid until destroy. */
fgo_status fgo_master_session_create(const fgo_master_session_desc *, fgo_master_session **out, fgo_arcade_storage *storage_out);
/* Unbinds first. */
void fgo_master_session_destroy(fgo_master_session *);

typedef struct {
    char id[FGO_PROFILE_ID_BYTES];
    uint32_t profile_id;                 /* the local identity the reader presents (local namespace, not an Aime value) */
    char backup[FGO_PROFILE_BACKUP_BYTES]; /* "" when the slot was unchanged since its newest backup, or empty */
    fgo_profile_info info;               /* the slot as inspected just before the bind */
} fgo_master_binding;

/* FGO_UNAVAILABLE: no such slot, or it is in use; FGO_INVALID: a slot is already bound, or the slot is DAMAGED (never
   played, so it is kept as it is for inspection); other statuses come from the store. */
fgo_status fgo_master_session_bind(fgo_master_session *, const char *id, uint64_t now_ns, uint64_t now_unix, fgo_master_binding *out);
/* Nothing bound: FGO_OK, no effect. */
fgo_status fgo_master_session_unbind(fgo_master_session *, uint64_t now_ns);
/* The bound slot's id, "" when none. */
const char *fgo_master_session_bound(const fgo_master_session *);
/* A new, empty slot (the game's own registration then fills it). */
fgo_status fgo_master_session_create_slot(fgo_master_session *, uint64_t now_unix, char id_out[FGO_PROFILE_ID_BYTES]);
const char *fgo_master_session_root(const fgo_master_session *);

typedef struct { uint64_t binds, unbinds, bind_failures, storage_reads, storage_writes, unbound_refusals; } fgo_master_session_stats;
void fgo_master_session_stats_get(const fgo_master_session *, fgo_master_session_stats *);

#ifdef __cplusplus
}
#endif
#endif
