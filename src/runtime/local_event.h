#ifndef FGO_LOCAL_EVENT_H
#define FGO_LOCAL_EVENT_H
#include "portable.h"
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Offline event archive. Host side, no guest address, nothing stored.

   WHAT IS VERIFIED (read in the image and played). The arcade's title server published the events it held in the login
   follow-up net_mgr::start: tlf_open_setting_list (one row per held event: tlf_open_id, times, tlf_scenario_id,
   singularity_id, shop_id, image_data_set_id, ...; reader 0xf028e0, row defaults 0x8499f0) and quest_force_setting_list
   (per-quest schedule: quest_id, quest_open, quest_close; reader 0xedbb00). The start handler 0xb80f20 copies both into the
   player record. The Terminal builds an ExtraEventButtonCell for a held event from the shipped event descriptor
   (rom/mst_data arms_mst_coop_event_setting, looked up by the row's image_data_set_id, 0x9ade80); the cell leads straight to
   the event singularity's quest list (0x93e550: type 1) when the descriptor's direct_quest_list is 1 and the quest manager
   knows the singularity. The event's quests, unlock chains, battles and results are the client's own (rom/single
   quest_prop_*.txt, the Grand Order path). Played: event 8021, quest 466, original battle and result (portable-s9-ev8).

   WHAT THIS IS. The offline replacement of the server's calendar: every installed single-player event whose descriptor is a
   direct quest list and whose quests ship with the game is held from 2000-01-01 to 2099-12-31, regardless of its historical
   dates; its quests are opened for that period. Nothing else is decided here: which quest is playable is the client's own
   unlock rule, the outcome is the battle's, results are stored by the existing quest store, rewards are not granted.
   Values the client defaults to when a row does not use them stay at those defaults: tlf_scenario_id -1 (no scenario),
   quest boss / rental party / Grail War / battle score -1, player skill 0, coop group 0, shop_exist 0, empty lists. */

enum { FGO_EVENT_MAX = 64, FGO_EVENT_QUEST_MAX = 2048 };

typedef struct {
    int32_t event_id;              /* key of the descriptor table (= the row's tlf_open_id) */
    int32_t image_data_set_id;     /* descriptor +0x20: the row's image_data_set_id (the Terminal's descriptor lookup) */
    int32_t shop_id;               /* descriptor +0x24 */
    int32_t singularity_id;        /* from the descriptor's event_2d_set QST_SING_nnnn; -1 when it names no singularity */
    uint8_t direct_quest_list;     /* descriptor +0x98 */
} fgo_event_descriptor;

typedef struct { uint32_t quest_id; int32_t singularity_id; uint8_t is_event; } fgo_event_quest;

typedef struct {
    uint32_t count;
    fgo_event_descriptor events[FGO_EVENT_MAX];   /* held events, newest descriptor first */
    uint32_t quest_count[FGO_EVENT_MAX];
} fgo_event_archive;

typedef struct { int all; uint32_t count; int32_t singularity[32]; } fgo_event_policy;

/* "all" (default when NULL or empty), "off" / "0" / "none", or a comma list of singularity ids. FGO_INVALID on anything else. */
fgo_status fgo_event_policy_parse(const char *text, fgo_event_policy *out);
/* The singularity named by an event_2d_set ("QST_SING_8021" -> 8021), -1 otherwise. */
int32_t fgo_event_singularity_of_set(const char *event_2d_set);
/* One rom/single quest_prop text: quest_id, singular_point_id and whether quest_type is EVENT. 1 when all were found. */
int fgo_event_parse_quest_prop(const char *text, size_t bytes, fgo_event_quest *out);
/* The held events: descriptors that name a singularity, are direct quest lists and have at least one EVENT quest, chosen by
   the policy; one per singularity (the highest descriptor id: a reissue); at most FGO_EVENT_MAX. */
fgo_status fgo_event_archive_build(const fgo_event_descriptor *descriptors, uint32_t descriptor_count, const fgo_event_quest *quests,
                                   uint32_t quest_count, const fgo_event_policy *policy, fgo_event_archive *out);
/* JSON arrays for the image's own readers (tlf_open_setting_list, quest_force_setting_list). Return the length written (no NUL),
   0 when capacity is too small. */
uint32_t fgo_event_open_rows_json(const fgo_event_archive *archive, char *out, uint32_t capacity);
uint32_t fgo_event_force_rows_json(const fgo_event_archive *archive, const fgo_event_quest *quests, uint32_t quest_count,
                                   char *out, uint32_t capacity);
#define FGO_EVENT_OPEN_TIME "2000-01-01T00:00:00+09:00"
#define FGO_EVENT_CLOSE_TIME "2099-12-31T23:59:59+09:00"

#ifdef __cplusplus
}
#endif
#endif
