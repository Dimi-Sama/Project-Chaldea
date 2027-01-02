#ifndef FGO_LOCAL_QUEST_H
#define FGO_LOCAL_QUEST_H
#include "arcade_service.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Local Grand Order quest progress of one Master (portable, host side, no guest address, no pointer).

   WHAT IS VERIFIED (read in the image). The client decides which quests are open from its own rom data and the per-quest
   RESULTS the title server returns in get_singularity_quest_progress (quest_progress_list, 0xd0-byte elements; reader
   0xe7aa50 / 0xedbef0, writer 0xf6e010). After a battle the client itself computes the new results and uploads them in
   the single_battle_result request (same element type, quest_progress_list at container +0x200). The answer's element
   reader takes these members (offsets in the 0xd0 element): singularity_id +0x60 (int), quest_id +0x64 (int), is_opened
   +0x68 (bool), best_result +0x6a (int16, -1 = never cleared), is_mission_all_clear +0x6c (bool), now_mission_no +0x6e
   (int16), time_for_sync +0x70 (time), is_qp_appear +0x98 (bool), is_get_first_clear_reward +0x99 (bool),
   quest_clear_for_mission +0xb8, best_clear_time +0xc4, best_result_rank +0xc8 (ints), and four material lists plus a
   printing-ticket list. The request element also carries clear_time +0xbc and result_rank +0xc0, which the answer does
   not read.

   WHAT THIS IS. The store keeps, per quest, exactly the scalar members the ORIGINAL CLIENT computed and sent in its own
   battle result, and gives them back in the answer. It decides nothing: no completion, no unlock, no reward, no merge
   rule of a server (a newer upload for a quest replaces the older one, as the client computed it from the older one).
   Not kept: the material / printing-ticket appearance lists (server reward data; answered empty) and time_for_sync.

   Persistence: one key per Master slot, one versioned and checksummed blob; a missing key is "no result yet"; a damaged
   blob is FGO_INVALID and is never overwritten. */

enum { FGO_LOCAL_QUEST_VERSION = 1, FGO_LOCAL_QUEST_MAX = 1000, FGO_LOCAL_QUEST_RECORD_BYTES = 33,
       FGO_LOCAL_QUEST_BLOB_MAX = 4 + 4 + 2 + FGO_LOCAL_QUEST_RECORD_BYTES * FGO_LOCAL_QUEST_MAX + 4 };
#define FGO_LOCAL_QUEST_KEY "quest.local"

typedef struct {
    int32_t singularity_id;
    uint32_t quest_id;                 /* 1 .. ; unique within the store */
    uint8_t is_opened, is_mission_all_clear, is_qp_appear, is_get_first_clear_reward;   /* 0 / 1 */
    int16_t best_result, now_mission_no;
    int32_t quest_clear_for_mission, clear_time, result_rank, best_clear_time, best_result_rank;
} fgo_quest_record;
typedef struct {
    uint16_t count;
    fgo_quest_record records[FGO_LOCAL_QUEST_MAX];   /* sorted by quest_id */
} fgo_local_quest;

int fgo_local_quest_valid(const fgo_local_quest *);
fgo_status fgo_local_quest_encode(const fgo_local_quest *, uint8_t *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_local_quest_decode(const uint8_t *blob, uint64_t bytes, fgo_local_quest *out);
/* FGO_OK with an empty store when the key was never written; FGO_INVALID if damaged. */
fgo_status fgo_local_quest_load(const fgo_arcade_storage *, fgo_local_quest *out);
/* Replaces or inserts the given records (1..FGO_LOCAL_QUEST_MAX, valid, distinct quest ids) and writes the store once.
   FGO_INVALID: a bad record, a damaged stored blob (never overwritten), or no room; nothing written then. */
fgo_status fgo_local_quest_put(const fgo_arcade_storage *, const fgo_quest_record *records, uint32_t count);
/* The stored records of one singularity, in quest order: up to `capacity` into out, the total in *count. */
uint32_t fgo_local_quest_of(const fgo_local_quest *, int32_t singularity_id, fgo_quest_record *out, uint32_t capacity);
/* The answer element as JSON text for the image's own reader 0xedbef0 (every member it requires; the lists empty,
   time_for_sync the reader's zero time). Returns the length written (without the NUL), or 0 if `capacity` is too small. */
uint32_t fgo_local_quest_json(const fgo_quest_record *records, uint32_t count, char *out, uint32_t capacity);

#ifdef __cplusplus
}
#endif
#endif
