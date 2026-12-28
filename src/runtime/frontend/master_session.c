#include "master_session.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct fgo_master_session {
    char root[FGO_PROFILE_PATH_BYTES];
    fgo_local_reader *reader;
    uint64_t (*entropy)(void *); void *entropy_user;
    /* the bound slot */
    char id[FGO_PROFILE_ID_BYTES];
    fgo_profile_lock *lock; fgo_profile_storage *store; fgo_arcade_storage inner;
    uint64_t bound_ns, bound_unix;
    fgo_master_session_stats stats;
};

/* The game's view of the Master store: the bound slot's, or nothing at all. */
static fgo_status forward_read(void *user, const char *key, void *out, uint64_t capacity, uint64_t *bytes) {
    fgo_master_session *s = user;
    if (!s->store) { ++s->stats.unbound_refusals; return FGO_UNAVAILABLE; }
    ++s->stats.storage_reads;
    return s->inner.read(s->inner.user, key, out, capacity, bytes);
}
static fgo_status forward_write(void *user, const char *key, const void *data, uint64_t bytes) {
    fgo_master_session *s = user;
    if (!s->store) { ++s->stats.unbound_refusals; return FGO_UNAVAILABLE; }
    ++s->stats.storage_writes;
    return s->inner.write(s->inner.user, key, data, bytes);
}

fgo_status fgo_master_session_create(const fgo_master_session_desc *d, fgo_master_session **out, fgo_arcade_storage *storage_out) {
    char root[FGO_HOST_PATH_CAPACITY]; fgo_master_session *s;
    if (out) *out = NULL;
    if (!d || !out || !storage_out || d->interface_version != FGO_MASTER_SESSION_VERSION || !d->profiles_root || !d->reader || !d->entropy ||
        fgo_host_root(d->profiles_root, root) != FGO_OK || strlen(root) >= FGO_PROFILE_PATH_BYTES) return FGO_INVALID;
    if (fgo_local_reader_bound(d->reader)) return FGO_INVALID; /* the reader must start without a profile */
    if (!(s = calloc(1, sizeof *s))) return FGO_UNAVAILABLE;
    strcpy(s->root, root);
    s->reader = d->reader; s->entropy = d->entropy; s->entropy_user = d->entropy_user;
    storage_out->user = s; storage_out->read = forward_read; storage_out->write = forward_write;
    *out = s;
    return FGO_OK;
}
void fgo_master_session_destroy(fgo_master_session *s) {
    if (!s) return;
    fgo_master_session_unbind(s, 0);
    free(s);
}
const char *fgo_master_session_bound(const fgo_master_session *s) { return s ? s->id : ""; }
const char *fgo_master_session_root(const fgo_master_session *s) { return s ? s->root : ""; }
void fgo_master_session_stats_get(const fgo_master_session *s, fgo_master_session_stats *out) { if (s && out) *out = s->stats; }

static void release(fgo_master_session *s) {
    if (s->store) fgo_profile_storage_close(s->store);
    if (s->lock) fgo_profile_lock_release(s->lock);
    s->store = NULL; s->lock = NULL; memset(&s->inner, 0, sizeof s->inner); s->id[0] = 0;
}

fgo_status fgo_master_session_bind(fgo_master_session *s, const char *id, uint64_t now_ns, uint64_t now_unix, fgo_master_binding *out) {
    char dir[FGO_PROFILE_PATH_BYTES]; fgo_profile_info info; fgo_status st;
    fgo_local_profile *profile = NULL; fgo_local_identity who;
    if (!s || !out || s->id[0] || fgo_profile_dir(s->root, id, dir) != FGO_OK) return FGO_INVALID;
    memset(out, 0, sizeof *out);
    if ((st = fgo_profile_inspect(s->root, id, &info)) != FGO_OK) { ++s->stats.bind_failures; return st; }
    if (info.in_use) { ++s->stats.bind_failures; return FGO_UNAVAILABLE; }
    if (info.state == FGO_PROFILE_DAMAGED) { ++s->stats.bind_failures; return FGO_INVALID; }
    /* 2. before the lock: the backup takes the lock itself (and fails while anyone holds it) */
    if (info.state != FGO_PROFILE_EMPTY) {
        st = fgo_profile_backup_changed(s->root, id, "session", now_unix, out->backup);
        if (st != FGO_OK) { ++s->stats.bind_failures; return st; }
    }
    /* 1. */
    if ((st = fgo_profile_lock_acquire(dir, &s->lock)) != FGO_OK) { s->lock = NULL; ++s->stats.bind_failures; return st; }
    /* 3. */
    if ((st = fgo_profile_storage_open(dir, &s->store, &s->inner)) != FGO_OK) { s->store = NULL; release(s); ++s->stats.bind_failures; return st; }
    /* 4. */
    { fgo_local_profile_desc pd = { FGO_LOCAL_PROFILE_VERSION, s->inner, s->entropy, s->entropy_user };
      st = fgo_local_profile_open(&pd, &profile); }
    if (st == FGO_OK) st = fgo_local_profile_identity(profile, &who);
    if (profile) fgo_local_profile_close(profile);
    if (st == FGO_OK) st = fgo_local_reader_bind(s->reader, &who, now_ns);
    if (st != FGO_OK) { release(s); ++s->stats.bind_failures; return st; }
    snprintf(s->id, sizeof s->id, "%s", id);
    s->bound_ns = now_ns; s->bound_unix = now_unix;
    /* 5. bookkeeping only: a failure here does not stop the session */
    fgo_profile_note_session(s->root, id, now_unix, 0);
    snprintf(out->id, sizeof out->id, "%s", id); out->profile_id = who.profile_id; out->info = info;
    ++s->stats.binds;
    return FGO_OK;
}

fgo_status fgo_master_session_unbind(fgo_master_session *s, uint64_t now_ns) {
    char id[FGO_PROFILE_ID_BYTES];
    if (!s) return FGO_INVALID;
    if (!s->id[0]) return FGO_OK;
    fgo_local_reader_bind(s->reader, NULL, now_ns);
    snprintf(id, sizeof id, "%s", s->id);
    release(s);
    /* after the lock is released: profile.meta is launcher-side text and needs no lock */
    if (now_ns > s->bound_ns) fgo_profile_note_session(s->root, id, s->bound_unix, (now_ns - s->bound_ns) / UINT64_C(1000000000));
    ++s->stats.unbinds;
    return FGO_OK;
}

fgo_status fgo_master_session_create_slot(fgo_master_session *s, uint64_t now_unix, char id_out[FGO_PROFILE_ID_BYTES]) {
    if (!s || !id_out) return FGO_INVALID;
    for (int attempt = 0; attempt < 8; ++attempt) {
        fgo_status st = fgo_profile_create(s->root, "", s->entropy(s->entropy_user), now_unix, id_out);
        if (st != FGO_UNAVAILABLE) return st; /* an id that exists already: another number */
    }
    return FGO_UNAVAILABLE;
}
