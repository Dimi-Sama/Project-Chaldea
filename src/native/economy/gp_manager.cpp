/* Native reconstruction of the GP manager (gp_manager.h). The order of service calls follows the original, because
   several of them are calls into translated code whose side effects (lazy initialisation, logging) must stay in order. */
#include "gp_manager.h"

#include <cstring>

namespace fgo::native::economy {

namespace {
/* The original's 32-bit arithmetic wraps; keep it defined in C++. */
inline std::int32_t add32(std::int32_t a, std::int32_t b) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b)); }
inline std::int32_t sub32(std::int32_t a, std::int32_t b) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b)); }
inline std::int32_t mul32(std::int32_t a, std::int32_t b) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) * static_cast<std::uint32_t>(b)); }
inline std::uint32_t umin(std::uint32_t a, std::uint32_t b) { return b < a ? b : a; }

/* The credit player's "game cost" argument: index 3, count 1 (0x103) in every GP use. */
constexpr std::uint32_t kSessionGameCost = 0x103;
} // namespace

/* ---- queries ---- */

GpStatistics GpManager::statistics() const {
    GpStatistics out;
    std::memcpy(&out, &s_.charged_by_reason[0], sizeof out);
    return out;
}

/* 0x7d3780: the plays left in the allowance; the player's kind 7/8/9 counts 1/3/5 extra plays as used. The manager's
   own state is not read (the argument is unused). */
std::int32_t GpManager::session_allowance() {
    const std::int32_t limit = io_.allowance_limit();
    std::int32_t used = io_.player_credits_used();
    if (io_.player_kind_applies()) {
        const std::int32_t kind = io_.player_kind();
        if (kind == 7) used = add32(used, 1);
        else if (kind == 8) return sub32(limit, add32(used, 3));
        else if (kind == 9) return sub32(limit, add32(used, 5));
    }
    return sub32(limit, used);
}

std::int32_t GpManager::allowance_after_held_credits() {
    const std::int32_t allowance = session_allowance();
    const std::int16_t held = static_cast<std::int16_t>(io_.credit_player_credits_raw());
    const std::int32_t left = sub32(allowance, held);
    return left < 0 ? 0 : left;
}

bool GpManager::can_afford(std::int32_t cost, bool count_allowance) {
    std::int32_t available = s_.balance;
    if (count_allowance) available = add32(available, mul32(session_allowance(), kGpPerCredit));
    return cost <= available;
}

/* 0x7d3d50: true when the GP that the allowance could still buy is not covered (the credits held plus those used are
   fewer than the allowance limit); false at once when the balance already covers the whole allowance. */
bool GpManager::allowance_short() {
    const std::int32_t limit = io_.allowance_limit();
    if (mul32(kGpPerCredit, limit) <= s_.balance) return false;
    std::int32_t used = io_.player_credits_used();
    if (io_.player_kind_applies()) {
        const std::int32_t kind = io_.player_kind();
        if (kind == 7) used = add32(used, 1);
        else if (kind == 8) used = add32(used, 3);
        else if (kind == 9) used = add32(used, 5);
    }
    const std::int32_t held = static_cast<std::int32_t>(io_.credit_player_credits_raw());
    return add32(held, used) < limit;
}

bool GpManager::session_over() {
    if (!io_.credit_service_idle()) return true;
    return session_allowance() < 1;
}

bool GpManager::credit_query() {
    if (!io_.credit_player_enabled()) return false;
    return io_.credit_player_query_48(kSessionGameCost);
}

bool GpManager::credit_query_clear() { return !credit_query(); }

/* 0x7d3280 (and its duplicate 0x7d32e0): the clock may run. The printer query is made whatever the flags say. */
bool GpManager::can_meter() {
    const bool exhausted = s_.exhausted != 0, suspended = s_.suspended_by_scene != 0, debug = io_.debug_pause();
    const bool printing = io_.printer_busy();
    return !printing && !debug && !suspended && !exhausted;
}

/* ---- ledger ---- */

void GpManager::notify(unsigned vtable_offset, std::int32_t amount, std::uint32_t reason) {
    /* MSVC vector<T*> walk with the count taken once, as the original loop does */
    const std::uint64_t first = s_.listeners.first, last = s_.listeners.last;
    const std::uint64_t count = last < first ? 0 : (last + 7 - first) >> 3;
    for (std::uint64_t i = 0; i < count; ++i) {
        const std::uint64_t listener = *reinterpret_cast<const std::uint64_t *>(static_cast<std::uintptr_t>(first + 8 * i));
        io_.notify_listener(listener, vtable_offset, amount, reason);
    }
}

void GpManager::charge_raw(std::int32_t amount, std::uint32_t reason) {
    if (amount < 0) return;
    s_.balance = sub32(s_.balance, amount);
    if (reason == kChargeClock) io_.player_clock_gp() = add32(io_.player_clock_gp(), amount);
    if (s_.balance < 0) s_.balance = 0;
    if (reason < kChargeReasons) s_.charged_by_reason[reason] = add32(s_.charged_by_reason[reason], amount);
    notify(0x08, amount, reason);
}

void GpManager::refund_raw(std::int32_t amount, std::uint32_t reason) {
    if (amount < 0) return;
    s_.balance = add32(s_.balance, amount);
    if (reason < kChargeReasons) s_.charged_by_reason[reason] = sub32(s_.charged_by_reason[reason], amount);
    notify(0x10, amount, reason);
}

void GpManager::charge(std::int32_t amount, std::uint32_t reason) {
    if (!io_.printer_busy() || reason != kChargeClock) {
        charge_raw(amount, reason);
        record_consume(static_cast<std::uint32_t>(amount));
    }
}

void GpManager::reserve(std::int32_t amount) {
    charge_raw(amount, kChargeReserved);
    s_.reserved = add32(s_.reserved, amount);
}

void GpManager::release_reserved(std::int32_t amount) {
    refund_raw(amount, kChargeReserved);
    s_.reserved = sub32(s_.reserved, amount);
}

void GpManager::settle_reserved() {
    if (s_.reserved == 0) return;
    record_consume(static_cast<std::uint32_t>(s_.reserved));
    s_.reserved = 0;
}

void GpManager::add_granted(GpStatistics &stats, std::uint32_t source, std::int32_t amount) {
    if (source < kGrantSources) stats.granted_by_source[source] = add32(stats.granted_by_source[source], amount);
}

void GpManager::apply_purchase(const GpPurchase &purchase) {
    record_set_from(purchase);
    const std::int32_t total = add32(static_cast<std::int32_t>(s_.record.bonus_gp), static_cast<std::int32_t>(s_.record.purchased_gp));
    s_.balance = total;
    s_.granted_total = total;
    add_granted(stats(), kGrantPurchase, total);
}

void GpManager::resume_from_backup() {
    record_load_from_backup();
    const std::int32_t total = add32(static_cast<std::int32_t>(s_.record.bonus_gp), static_cast<std::int32_t>(s_.record.purchased_gp));
    s_.balance = total;
    add_granted(stats(), kGrantResume, total);
}

bool GpManager::grant_session_credit() {
    if (!io_.take_session_credit()) return false;
    s_.record.purchased_gp += static_cast<std::uint32_t>(kGpPerCredit);
    s_.record.credits += 1;
    persist_record();
    s_.balance = add32(s_.balance, kGpPerCredit);
    s_.granted_total = add32(s_.granted_total, kGpPerCredit);
    add_granted(stats(), kGrantSessionCredit, kGpPerCredit);
    record_credit_use();
    return true;
}

void GpManager::add_purchase(const GpPurchase &purchase) {
    record_add(purchase); /* the original ignores whether the record accepted it */
    const std::int32_t added = add32(static_cast<std::int32_t>(purchase.bonus_gp), static_cast<std::int32_t>(purchase.gp));
    s_.balance = add32(s_.balance, added);
    s_.granted_total = add32(s_.granted_total, added);
    add_granted(stats(), kGrantAddedPurchase, added);
}

void GpManager::reset_record() {
    std::memset(&s_.record, 0, 0x10);
    std::memset(s_.record.stamp, 0, sizeof s_.record.stamp);
    s_.record_resumed = 0;
    persist_record();
}

/* 0x7d2f80: with the credit unit enabled, add the cost of one session credit to the player's credits used. */
void GpManager::record_credit_use() {
    if (!io_.credit_player_enabled()) return;
    std::int32_t &used = io_.player_credits_used();
    const std::int32_t cost = io_.credit_player_game_cost(kSessionGameCost);
    used = add32(used, cost);
}

/* ---- record ---- */

void GpManager::persist_record() {
    std::memcpy(&io_.backup_record(), &s_.record, kPersistedBytes);
    io_.commit_backup();
}

void GpManager::record_set_from(const GpPurchase &purchase) {
    s_.record.purchased_gp = purchase.gp;
    s_.record.consumed_gp = 0;
    s_.record.credits = purchase.credits;
    s_.record.bonus_gp = purchase.bonus_gp;
    std::memcpy(s_.record.stamp, purchase.stamp, sizeof s_.record.stamp);
    s_.record_resumed = 0;
    persist_record();
}

void GpManager::record_load_from_backup() {
    std::memcpy(&s_.record, &io_.backup_record(), kPersistedBytes);
    s_.record_resumed = s_.record.consumed_gp != 0;
    persist_record();
}

/* 0x7d46f0: bonus GP first, then purchased GP; every 300 GP consumed settles one credit (reported to the credit
   service), one fewer the first time after a resume (that credit was reported before the resume). */
void GpManager::record_consume(std::uint32_t amount) {
    GpPurchaseRecord &r = s_.record;
    if (r.bonus_gp != 0) {
        const std::uint32_t from_bonus = umin(amount, r.bonus_gp);
        r.bonus_gp -= from_bonus;
        amount -= from_bonus;
    }
    const std::uint32_t from_purchase = umin(amount, r.purchased_gp);
    r.consumed_gp += from_purchase;
    r.purchased_gp -= from_purchase;
    std::uint32_t settled = r.consumed_gp / static_cast<std::uint32_t>(kGpPerCredit);
    if (settled != 0) {
        r.consumed_gp %= static_cast<std::uint32_t>(kGpPerCredit);
        settled = umin(settled, r.credits);
        r.credits -= settled;
        if (s_.record_resumed) {
            s_.record_resumed = 0;
            settled -= 1;
        }
        io_.report_settled_credits(settled);
    }
    persist_record();
}

bool GpManager::record_add(const GpPurchase &purchase) {
    if (static_cast<std::int32_t>(purchase.gp) != mul32(kGpPerCredit, static_cast<std::int32_t>(purchase.credits))) return false;
    s_.record.purchased_gp += purchase.gp;
    s_.record.bonus_gp += purchase.bonus_gp;
    s_.record.credits += purchase.credits;
    persist_record();
    return true;
}

/* ---- clock ---- */

void GpManager::start_clock() {
    if (s_.clock_mode == 1) return;
    if (io_.clock_hold()) return;
    s_.meter_countdown = kFramesPerSecond;
    s_.clock_mode = (s_.free_time_frames > 0) ? 2 : 1;
}

void GpManager::stop_clock() {
    s_.clock_mode = 0;
    reset_if_stopped();
}

void GpManager::reset_if_stopped() {
    if (s_.clock_mode != 0) return;
    s_.balance = 0;
    s_.reserved = 0;
    s_.free_time_frames = 0;
    s_.exhausted = 0;
    std::memset(&s_.record, 0, 0x10);
    std::memset(s_.record.stamp, 0, sizeof s_.record.stamp);
    s_.record_resumed = 0;
    std::memset(&s_.charged_by_reason[0], 0, sizeof(GpStatistics));
    s_.granted_total = 0;
    io_.reset_gp_display();
}

void GpManager::start_free_time(std::int32_t seconds) {
    if (io_.clock_hold()) return;
    s_.clock_mode = 2;
    s_.free_time_frames = mul32(seconds, kFramesPerSecond);
}

void GpManager::extend_free_time(std::int32_t seconds, bool force) {
    const std::int32_t frames = mul32(seconds, kFramesPerSecond);
    if (!force && s_.free_time_frames > frames) return;
    s_.free_time_frames = frames;
    if (!io_.clock_hold() && s_.clock_mode == 1) s_.clock_mode = 2;
}

/* 0x7d27e0, task update. Returns 1 only when the continue phase is Finished (the task system's "done"). */
std::int32_t GpManager::update() {
    switch (s_.continue_phase) {
    case 0: break;
    case 1:
        s_.continue_saved_value = io_.session_value_0d4();
        io_.set_session_value_0d4(0);
        io_.open_continue_window();
        s_.continue_phase = 2;
        [[fallthrough]];
    case 2:
        if (io_.continue_window_alive()) return 0;
        io_.set_session_value_0d4(s_.continue_saved_value);
        if (io_.continue_window_result() == 1) {
            mark_exhausted();
            io_.end_play_session();
        }
        s_.continue_phase = 0;
        return 0;
    case 3: return 1;
    default: return 0;
    }

    s_.frame_flag = 0;
    if (s_.clock_mode != 1) {
        if (s_.clock_mode != 2) return 0;
        /* free time: a credit unit that is enabled, not in free play and flags +0x20 renews the free time instead */
        if (io_.credit_player_enabled() && !io_.credit_player_free_play() && io_.credit_player_flag_20()) {
            extend_free_time(io_.calendar_free_time_seconds(), false);
            return 0;
        }
        if (!can_meter()) return 0;
        if (s_.free_time_frames > 0) {
            if (io_.printer_busy()) return 0;
            s_.free_time_frames = sub32(s_.free_time_frames, 1);
            return 0;
        }
        start_clock();
        return 0;
    }

    if (can_meter()) {
        bool charged_or_counting = false;
        if (s_.meter_countdown < 1) {
            if (s_.balance > 0) {
                charge(1, kChargeClock);
                s_.meter_countdown = kFramesPerSecond;
                charged_or_counting = true;
            }
        } else {
            s_.meter_countdown = sub32(s_.meter_countdown, 1);
            charged_or_counting = true;
        }
        if (!(charged_or_counting && s_.balance > 0)) {
            if (!exhausted()) {
                if (io_.game_mode() == 4) {
                    mark_exhausted();
                    return 0;
                }
                s_.continue_phase = 1;
            }
        }
    }
    if (io_.credit_player_enabled() && !io_.credit_player_free_play() && io_.credit_player_flag_20())
        start_free_time(io_.calendar_free_time_seconds());
    return 0;
}

} // namespace fgo::native::economy
