/* The standalone play session: what replaces the arcade GP economy in a single-player PORTABLE session.
 *
 * The arcade sells play time. A Master's session begins with a GP purchase (the BUY_GP window, 300 GP per credit), the
 * GP manager (gp_manager.h) then charges 1 GP per second after a free-time countdown, quests reserve a GP price, and an
 * empty balance opens the paid CONTINUE_WINDOW whose answer ends the session. With the cabinet in free play the GP is
 * free, but the clock, the prices and the session end still run.
 *
 * A standalone session has no purchase, no clock and no session end by time. It is not a free-GP answer: no GP is ever
 * granted, the balance stays 0, the persistent purchase record is not touched, nothing is charged, settled or reported
 * to a credit service, and the continue window is never opened. What changes, transition by transition:
 *
 *   session start   a returning Master's selector (0x88d660) takes the original's own no-purchase branch (states 9 ->
 *                   0xb -> 10: play-begin 0x7c78c0(0), then the Terminal) instead of the GP window (states 4 -> 5). The
 *                   branch is chosen by the card-read result the selector reads (0x889970): 7 instead of 4, for the
 *                   selector's own calls only. New Masters already begin this way (decision D-5, CARD_ENTRY_MAIN).
 *   ledger          purchase, resume, added purchase, session credit, charge, reserve, release, settle, refund and the
 *                   record operations do nothing: there is no GP to move.
 *   clock           start, free time, extension and halt do nothing; the update never meters and never opens the
 *                   continue window. Stop keeps its original reset (everything is 0 anyway).
 *   quest price     a quest's GP price (0x7a11b0, read by the quest list, the quest start panel and the reservation) is
 *                   0: playing a quest is not sold in a standalone session. The quest's separate CONTINUE price (+0x124)
 *                   is not changed, so the paid continuation stays unavailable (balance 0 < price): it is not faked.
 *   play-time gates about twenty screens ask "is there play time left" as `balance > 0 || free time > 0` before they
 *                   let the player act (quest start, summon, synthesis, present box, Terminal, ...). At those call sites
 *                   only (kGateSites, each one checked in the disassembly to test the value against zero and nothing
 *                   else) the free-time getter answers the session's own state, play_time_remains(): play time is left
 *                   until the player ends the session (the original give-up). Every other reader (the GP HUD's
 *                   countdown, quest info) reads the real 0.
 *   GP HUD          the GP_INFO task's display requests resolve to its own hidden state, so the GP meter, the
 *                   countdown and the credit line are not drawn (the HUD is not interactive: the only GP purchase
 *                   window openers are the selector and new-player registration, both on the no-purchase path).
 *   start caution   the quest start panel's "you may not have enough GP" caution (can_afford of start + continue price,
 *                   0x5110f0) is not shown: it warns about the arcade's paid continuation.
 *
 * Kept as in the original: give-up (the player ending the session), the suspension flags, the statistics, the credit
 * unit queries (they read the cabinet's free-play credit unit and do not move anything).
 *
 * Not handled yet, with their original behaviour (balance 0): GP shop purchases (limited shop 0x7d3b10/0x7d4080, my room
 * charge reason 6, VS net reservation), which therefore stay unavailable; the give-up dialog's GP -> Friend Point
 * settlement (0 GP gives 0 points).
 *
 * Switch: FGO_SESSION=standalone (default in PORTABLE) | arcade (the reconstructed GP economy, research path; also what
 * FGO_NATIVE=gp:compare and gp:translated run). LEGACY_REAL and DIAGNOSTIC never bind anything.
 */
#ifndef FGO_NATIVE_ECONOMY_STANDALONE_SESSION_H
#define FGO_NATIVE_ECONOMY_STANDALONE_SESSION_H

#include "gp_manager.h"

#include <cstddef>
#include <cstdint>

namespace fgo::native::economy {

enum class SessionModel : std::uint8_t { Arcade, Standalone };
/* FGO_SESSION, read once: "arcade" selects the arcade economy, anything else (or unset) the standalone session. */
SessionModel configured_session_model();
const char *session_model_name(SessionModel model);

/* A consumer call site whose question the standalone session answers itself (return address of the call). */
enum class SiteAnswer : std::uint8_t {
    PlayTimeRemains,   /* free-time getter 0x7d3810 at a `balance > 0 || free time > 0` gate: 1 */
    NoGpCaution,       /* can_afford 0x7d3b10 choosing the quest start panel's GP caution text: true */
};
struct ConsumerSite {
    std::uint32_t return_rva;    /* the instruction after the call */
    std::uint32_t getter_rva;    /* 0x7d3810 or 0x7d3b10 */
    std::uint32_t consumer_rva;  /* the calling function */
    SiteAnswer answer;
    const char *consumer;        /* RTTI owner or what the function does */
};
const ConsumerSite *consumer_sites(std::size_t &count);
const ConsumerSite *find_consumer_site(std::uint32_t getter_rva, std::uint32_t return_rva);

/* The selector whose card-read questions choose the session start (0x88d660, 1,855 bytes). */
inline constexpr std::uint32_t kSelectorRva = 0x88d660, kSelectorEnd = 0x88d660 + 1855;
inline constexpr std::uint32_t kCardResultExistingPlayer = 4, kCardResultNoPurchase = 7;

/* The session's answers. State stays in the GP manager's guest object (all zero in a standalone session). */
class StandaloneSession {
public:
    explicit StandaloneSession(GpManagerState &state) : s_(state) {}

    /* 0x7d27e0: no clock, no continue window; the per-frame flag is cleared as the original does on every update. */
    std::int32_t update() {
        s_.frame_flag = 0;
        return 0;
    }
    /* The session's own state, the one question every play-time gate asks: a standalone session has no time limit, so it
       has play time until the player ends it. Ending it is the original give-up (game_giveup::GameGiveup marks the
       manager exhausted through 0x7d42e0, kept as in the original); the original stop/reset at the end of the session
       (0x7d4300 -> 0x7d4170) clears the mark for the next one. */
    bool play_time_remains() const { return s_.exhausted == 0; }
    /* 0x7d3810: at a gate site, the session state in the gate's own terms (1 = the smallest positive value it tests
       for); every other reader gets the real value. */
    std::int32_t free_time_frames(std::uint32_t return_rva) const {
        const ConsumerSite *site = find_consumer_site(0x7d3810, return_rva);
        if (site && site->answer == SiteAnswer::PlayTimeRemains) return play_time_remains() ? 1 : 0;
        return s_.free_time_frames;
    }
    /* 0x7d2260 / 0x7d2270: the GP HUD's display request (-1 hidden, 0 "no GP", 1 GP shown, 2..4 animations). The HUD
       (gp_info::GpInfo, task GP_INFO) shows the GP balance, the free-time countdown and the credit line; none of them
       exists in a standalone session, so every request is the original's own hidden state -1 (0x7cf500 then runs
       0x7d2280(this, 0): visible flag +0xd2 cleared, layout animations stopped). */
    static constexpr std::int32_t kHudHidden = -1;
    static std::int32_t hud_display_request(std::int32_t /*requested*/) { return kHudHidden; }
    /* 0x7d3b10: the original rule on the (empty) balance, except where the question is the arcade's GP caution. */
    bool can_afford(std::int32_t cost, std::uint32_t return_rva) const {
        const ConsumerSite *site = find_consumer_site(0x7d3b10, return_rva);
        if (site && site->answer == SiteAnswer::NoGpCaution) return true;
        return cost <= s_.balance;
    }
    /* 0x889970 for the selector: the existing player's session begins on the no-purchase branch. */
    static std::uint32_t card_read_result(std::uint32_t stored, std::uint32_t return_rva) {
        const bool selector = return_rva > kSelectorRva && return_rva < kSelectorEnd;
        return selector && stored == kCardResultExistingPlayer ? kCardResultNoPurchase : stored;
    }
    /* 0x7a11b0 */
    static std::int32_t quest_gp_price() { return 0; }

private:
    GpManagerState &s_;
};

} // namespace fgo::native::economy

#endif
