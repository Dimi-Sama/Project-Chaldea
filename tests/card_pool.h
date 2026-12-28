/* An invented card pool for the tests: 120 cards, 6, 37, 68, 99, 130, ..., their Servants numbered from 1. The real one is read
   from the player's game. Not in it: 0, 1, 131, 4012. */
#ifndef FGO_TEST_CARD_POOL_H
#define FGO_TEST_CARD_POOL_H
#include "local_summon.h"
enum { TEST_POOL_CARDS = 120 };
static inline fgo_status test_card_pool(fgo_status (*set)(const fgo_summon_entry *, uint32_t)) {
    fgo_summon_entry e[TEST_POOL_CARDS];
    for (unsigned i = 0; i < TEST_POOL_CARDS; ++i) { e[i].trading_card_id = (uint16_t)(6 + 31 * i); e[i].unique_id = (uint16_t)(i + 1); }
    return set(e, TEST_POOL_CARDS);
}
#endif
