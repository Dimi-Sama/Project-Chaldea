/* The GP manager's place in the running game: the RVA bindings of the native GpManager (gp_manager.h), the services it
 * takes from code that is still translated, and the subsystem description used by the registry's compare mode.
 *
 * Bound: every function of the manager band 0x7d2750..0x7d4730 that holds ledger or clock logic, as member function and
 * as the global wrapper that fetches the singleton (0x7d3860) first. Left translated, by design: the time-of-day tariff (0x7d3590/0x7d36a0, 0x7d3890/0x7d3930, 0x7d3950)
 * and the predicates built on it (0x7d3c00/0x7d3c20, 0x7d3c80, 0x7d3a80, 0x7d3060/0x7d30f0, 0x7d3110/0x7d31a0), the task
 * glue (constructor, destructor 0x7d2750, start 0x7d3340/0x7d33e0, kill 0x7d3870, empty slots), and the std::vector
 * instantiations of the listener list (0x7d2b40, 0x7d2c40, 0x7d2cd0, 0x7d2fe0, 0x7d3400, 0x7d40a0 and their callers
 * 0x7d2df0/0x7d2e10, 0x7d4130/0x7d4150).
 *
 * Constants below are addresses the original getters return (0x2c1d70 -> backup GP record, 0xb878c0 -> player record,
 * 0x9cdfe0 -> calendar, 0x7cef40/0x7cf230 -> session value, 0x7c9680 -> continue window result): reading them directly is
 * what those getters do. Getters with logic (lazy statics, task lookups) are called.
 */
#include "gp_manager.h"
#include "standalone_session.h"

#include "../core/native_registry.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace fgo::native::economy {
namespace {

constexpr std::uint32_t kGpManagerRva = 0x1c54600;       /* the singleton (0x7d3860 returns it) */
constexpr std::uint32_t kBackupGpRecordRva = 0x1c15f58;  /* 0x2c1d70 / 0x2c1d60 */
constexpr std::uint32_t kPlayerRecordRva = 0x1c92b10;    /* 0xb878c0 (0xb87860 / 0xb84c40 return their argument) */
constexpr std::uint32_t kCalendarRva = 0x1c7afd0;        /* 0x9cdfe0 */
constexpr std::uint32_t kSessionValueRva = 0x1c54244;    /* 0x7cef40 / 0x7cf230 */
constexpr std::uint32_t kContinueResultRva = 0x1c53d58;  /* 0x7c9680 */
constexpr std::uint32_t kDebugFlagsRva = 0x1f15ef2;      /* bit 0 pauses the clock */

GpManagerState &singleton() { return *guest_ptr<GpManagerState>(image_address(kGpManagerRva)); }

/* Services backed by the running game. One instance; the registry only enters bindings on the main guest thread. */
class GuestGpServices final : public GpServices {
public:
    cpu *s = nullptr;
    bool dry = false;
    bool inconclusive = false;
    bool dry_continue_change = false;
    std::uint64_t dry_effects = 0;

    void begin(cpu *state) {
        s = state;
        credit_player_ = 0;
    }

    GpPurchaseRecord &backup_record() override { return *guest_ptr<GpPurchaseRecord>(image_address(kBackupGpRecordRva)); }
    void commit_backup() override { effect(0x2c1990); }

    std::int32_t &player_clock_gp() override { return *guest_ptr<std::int32_t>(image_address(kPlayerRecordRva) + 0x280); }
    std::int32_t &player_credits_used() override { return *guest_ptr<std::int32_t>(image_address(kPlayerRecordRva) + 0x14); }
    std::int32_t player_kind() override { return *guest_ptr<std::int32_t>(image_address(kPlayerRecordRva) + 0x10); }
    bool player_kind_applies() override { return *guest_ptr<std::uint8_t>(image_address(kPlayerRecordRva) + 0x1a) != 0; }
    std::int32_t allowance_limit() override {
        const std::uint64_t counters = call(0xe46470);
        return static_cast<std::int32_t>(call(0xe46880, {counters}));
    }

    bool credit_player_enabled() override { return low8(vcall(credit_player(), 0x08)); }
    std::uint64_t credit_player_credits_raw() override { return vcall(credit_player(), 0x18); }
    bool credit_player_free_play() override { return low8(vcall(credit_player(), 0x28)); }
    bool credit_player_flag_20() override { return low8(vcall(credit_player(), 0x38)); }
    std::int32_t credit_player_game_cost(std::uint32_t arg) override { return static_cast<std::int32_t>(vcall(credit_player(), 0x40, arg)); }
    bool credit_player_query_48(std::uint32_t arg) override { return low8(vcall(credit_player(), 0x48, arg)); }
    bool take_session_credit() override {
        if (dry) { inconclusive = true; ++dry_effects; return false; } /* pays a credit: its answer cannot be predicted */
        return low8(call(0x7c7650));
    }
    void report_settled_credits(std::uint32_t credits) override { effect(0x7c75a0, {credits}); }
    bool credit_service_idle() override { return low8(call(0x7c7610)); }

    bool printer_busy() override {
        const std::uint64_t printer = call(0xde1080);
        return low8(vcall(printer, 0x48));
    }
    bool clock_hold() override { return low8(call(0x847410)); }
    bool debug_pause() override { return (*guest_ptr<std::uint8_t>(image_address(kDebugFlagsRva)) & 1) != 0; }
    std::int32_t game_mode() override { return static_cast<std::int32_t>(call(0x27e9e0)); }
    std::int32_t calendar_free_time_seconds() override { return *guest_ptr<std::int32_t>(image_address(kCalendarRva) + 0x30); }

    std::int32_t session_value_0d4() override { return *guest_ptr<std::int32_t>(image_address(kSessionValueRva)); }
    void set_session_value_0d4(std::int32_t value) override {
        /* the dry run leaves the captured session value as it was: not comparable */
        if (dry) { ++dry_effects; dry_continue_change = true; inconclusive = true; return; }
        *guest_ptr<std::int32_t>(image_address(kSessionValueRva)) = value;
    }
    void open_continue_window() override { dry_continue_change |= dry; effect(0x7c9640); }
    bool continue_window_alive() override {
        if (dry && dry_continue_change) inconclusive = true; /* the dry run did not open it */
        return low8(call(0x7c9690));
    }
    std::int32_t continue_window_result() override { return *guest_ptr<std::int32_t>(image_address(kContinueResultRva)); }
    void end_play_session() override { effect(0x7cf210); }
    void reset_gp_display() override { effect(0x7d20d0); }

    void notify_listener(std::uint64_t listener, unsigned vtable_offset, std::int32_t amount, std::uint32_t reason) override {
        if (dry) { ++dry_effects; return; }
        /* the original passes the address of a {amount, reason} pair on its stack; host memory is guest memory */
        change_.amount = amount;
        change_.reason = reason;
        vcall(listener, vtable_offset, guest_address(&change_));
    }

private:
    struct Change { std::int32_t amount; std::uint32_t reason; };
    Change change_{};
    std::uint64_t credit_player_ = 0;

    static bool low8(std::uint64_t rax) { return static_cast<std::uint8_t>(rax) != 0; }

    std::uint64_t call(std::uint32_t rva, std::initializer_list<std::uint64_t> args = {}) {
        std::uint64_t a[4] = {};
        unsigned n = 0;
        for (std::uint64_t v : args) if (n < 4) a[n++] = v;
        return Registry::instance().services().call(s, image_address(rva), a, n);
    }
    std::uint64_t vcall(std::uint64_t object, unsigned offset, std::uint64_t arg = 0) {
        const std::uint64_t vtable = *guest_ptr<std::uint64_t>(object);
        const std::uint64_t target = *guest_ptr<std::uint64_t>(vtable + offset);
        const std::uint64_t a[2] = {object, arg};
        return Registry::instance().services().call(s, target, a, 2);
    }
    /* The credit manager's player 0 (0x250c20 then vtable +0x40(0)); the original asks again at each use, the answer is
       the same object within one call of the manager. */
    std::uint64_t credit_player() {
        if (!credit_player_) credit_player_ = vcall(call(0x250c20), 0x40, 0);
        return credit_player_;
    }
    void effect(std::uint32_t rva, std::initializer_list<std::uint64_t> args = {}) {
        if (dry) { ++dry_effects; return; }
        call(rva, args);
    }
};

GuestGpServices services;

GpManager manager_at(std::uint64_t self) { return GpManager(*guest_ptr<GpManagerState>(self), services); }
GpManager manager() { return GpManager(singleton(), services); }
GpPurchase purchase_at(std::uint64_t address) {
    GpPurchase p;
    std::memcpy(&p, guest_ptr<void>(address), sizeof p);
    return p;
}

/* ---- bindings: each reads its arguments like the original, runs the native logic, returns like the original ---- */
#define GP_BIND(name, ...) \
    void name(GuestCall &c) { services.begin(c.state()); __VA_ARGS__; c.finish(); }

GP_BIND(gp_balance, c.return_i32(manager().balance()))
GP_BIND(gp_balance_fifths, c.return_i32(manager().balance_fifths()))
GP_BIND(gp_has_balance_m, c.return_bool(manager_at(c.arg(0)).has_balance()))
GP_BIND(gp_has_balance, c.return_bool(manager().has_balance()))
GP_BIND(gp_has_reserved_m, c.return_bool(manager_at(c.arg(0)).has_reserved()))
GP_BIND(gp_has_reserved, c.return_bool(manager().has_reserved()))
GP_BIND(gp_allowance_after_held_m, c.return_i32(manager_at(c.arg(0)).allowance_after_held_credits()))
GP_BIND(gp_allowance_after_held, c.return_i32(manager().allowance_after_held_credits()))
GP_BIND(gp_statistics_m, {
    const GpStatistics stats = manager_at(c.arg(0)).statistics();
    std::memcpy(guest_ptr<void>(c.arg(1)), &stats, sizeof stats);
    c.return_u64(c.arg(1));
})
GP_BIND(gp_statistics, {
    const GpStatistics stats = manager().statistics();
    std::memcpy(guest_ptr<void>(c.arg(0)), &stats, sizeof stats);
    c.return_u64(c.arg(0));
})
GP_BIND(gp_reserved_m, c.return_i32(manager_at(c.arg(0)).reserved()))
GP_BIND(gp_reserved, c.return_i32(manager().reserved()))
GP_BIND(gp_session_allowance_m, c.return_i32(manager().session_allowance()))
GP_BIND(gp_session_allowance, c.return_i32(manager().session_allowance()))
GP_BIND(gp_free_time_frames, c.return_i32(manager().free_time_frames()))
GP_BIND(gp_granted_total, c.return_i32(manager().granted_total()))
GP_BIND(gp_frame_flag, c.return_bool(manager().frame_flag()))
GP_BIND(gp_halted_and_idle, c.return_bool(manager().halted_and_idle()))
GP_BIND(gp_can_afford, c.return_bool(manager().can_afford(c.arg_i32(0), c.arg_bool(1))))
GP_BIND(gp_exhausted_m, c.return_bool(manager_at(c.arg(0)).exhausted()))
GP_BIND(gp_exhausted, c.return_bool(manager().exhausted()))
GP_BIND(gp_credit_query, c.return_bool(manager().credit_query()))
GP_BIND(gp_continue_idle, c.return_bool(manager().continue_idle()))
GP_BIND(gp_credit_query_clear, c.return_bool(manager().credit_query_clear()))
GP_BIND(gp_credit_query_clear_w, c.return_bool(manager().credit_query_clear()))
GP_BIND(gp_clock_stopped, c.return_bool(manager().clock_is(ClockMode::Stopped)))
GP_BIND(gp_clock_metering, c.return_bool(manager().clock_is(ClockMode::Metering)))
GP_BIND(gp_clock_halted, c.return_bool(manager().clock_is(ClockMode::Halted)))
GP_BIND(gp_clock_free_time, c.return_bool(manager().clock_is(ClockMode::FreeTime)))
GP_BIND(gp_allowance_short_m, c.return_bool(manager_at(c.arg(0)).allowance_short()))
GP_BIND(gp_session_over_m, c.return_bool(manager().session_over()))
GP_BIND(gp_session_over, c.return_bool(manager().session_over()))
GP_BIND(gp_can_meter_m, c.return_bool(manager_at(c.arg(0)).can_meter()))
GP_BIND(gp_charge_m, manager_at(c.arg(0)).charge(c.arg_i32(1), c.arg_u32(2)))
GP_BIND(gp_charge, manager().charge(c.arg_i32(0), c.arg_u32(1)))
GP_BIND(gp_charge_raw_m, manager_at(c.arg(0)).charge_raw(c.arg_i32(1), c.arg_u32(2)))
GP_BIND(gp_refund_raw_m, manager_at(c.arg(0)).refund_raw(c.arg_i32(1), c.arg_u32(2)))
GP_BIND(gp_release_reserved_m, manager_at(c.arg(0)).release_reserved(c.arg_i32(1)))
GP_BIND(gp_release_reserved, manager().release_reserved(c.arg_i32(0)))
GP_BIND(gp_settle_reserved_m, manager_at(c.arg(0)).settle_reserved())
GP_BIND(gp_settle_reserved, manager().settle_reserved())
GP_BIND(gp_reserve_m, manager_at(c.arg(0)).reserve(c.arg_i32(1)))
GP_BIND(gp_reserve, manager().reserve(c.arg_i32(0)))
GP_BIND(gp_reset_if_stopped_m, manager_at(c.arg(0)).reset_if_stopped())
GP_BIND(gp_reset_record_m, manager_at(c.arg(0)).reset_record())
GP_BIND(gp_reset_record, manager().reset_record())
GP_BIND(gp_clear_free_time, manager().clear_free_time())
GP_BIND(gp_set_frame_flag_m, manager_at(c.arg(0)).set_frame_flag())
GP_BIND(gp_set_frame_flag, manager().set_frame_flag())
GP_BIND(gp_mark_exhausted_m, manager_at(c.arg(0)).mark_exhausted())
GP_BIND(gp_mark_exhausted, manager().mark_exhausted())
GP_BIND(gp_stop_clock_m, manager_at(c.arg(0)).stop_clock())
GP_BIND(gp_stop_clock, manager().stop_clock())
GP_BIND(gp_start_clock_m, manager_at(c.arg(0)).start_clock())
GP_BIND(gp_start_clock, manager().start_clock())
GP_BIND(gp_halt_clock_m, manager_at(c.arg(0)).halt_clock())
GP_BIND(gp_halt_clock, manager().halt_clock())
GP_BIND(gp_start_free_time_m, manager_at(c.arg(0)).start_free_time(c.arg_i32(1)))
GP_BIND(gp_start_free_time, manager().start_free_time(c.arg_i32(0)))
GP_BIND(gp_extend_free_time_m, manager_at(c.arg(0)).extend_free_time(c.arg_i32(1), c.arg_bool(2)))
GP_BIND(gp_extend_free_time, manager().extend_free_time(c.arg_i32(0), c.arg_bool(1)))
GP_BIND(gp_set_suspended_by_caller_m, manager_at(c.arg(0)).set_suspended_by_caller(static_cast<std::uint8_t>(c.arg(1))))
GP_BIND(gp_set_suspended_by_caller, manager().set_suspended_by_caller(static_cast<std::uint8_t>(c.arg(0))))
GP_BIND(gp_set_suspended_by_scene_m, manager_at(c.arg(0)).set_suspended_by_scene(static_cast<std::uint8_t>(c.arg(1))))
GP_BIND(gp_set_suspended_by_scene, manager().set_suspended_by_scene(static_cast<std::uint8_t>(c.arg(0))))
GP_BIND(gp_record_set_from, {
    /* 0x7d4500 runs on the record (+0xb4) of the manager that owns it */
    GpManager(*guest_ptr<GpManagerState>(c.arg(0) - offsetof(GpManagerState, record)), services).record_set_from(purchase_at(c.arg(1)));
    c.return_u64(1);
})
GP_BIND(gp_apply_purchase_m, manager_at(c.arg(0)).apply_purchase(purchase_at(c.arg(1))))
GP_BIND(gp_apply_purchase, manager().apply_purchase(purchase_at(c.arg(0))))
GP_BIND(gp_record_load, {
    GpManager(*guest_ptr<GpManagerState>(c.arg(0) - offsetof(GpManagerState, record)), services).record_load_from_backup();
    c.return_u64(1);
})
GP_BIND(gp_resume_m, manager_at(c.arg(0)).resume_from_backup())
GP_BIND(gp_resume, manager().resume_from_backup())
GP_BIND(gp_record_consume, {
    GpManager(*guest_ptr<GpManagerState>(c.arg(0) - offsetof(GpManagerState, record)), services).record_consume(c.arg_u32(1));
    c.return_u64(1);
})
GP_BIND(gp_record_add, {
    const bool added = GpManager(*guest_ptr<GpManagerState>(c.arg(0) - offsetof(GpManagerState, record)), services).record_add(purchase_at(c.arg(1)));
    c.return_u64(added ? 1 : 0);
})
GP_BIND(gp_add_purchase_m, manager_at(c.arg(0)).add_purchase(purchase_at(c.arg(1))))
GP_BIND(gp_add_purchase, manager().add_purchase(purchase_at(c.arg(0))))
GP_BIND(gp_grant_session_credit_m, c.return_u64(manager_at(c.arg(0)).grant_session_credit() ? 1 : 0))
GP_BIND(gp_grant_session_credit, c.return_u64(manager().grant_session_credit() ? 1 : 0))
GP_BIND(gp_record_credit_use, manager().record_credit_use())
GP_BIND(gp_add_granted, {
    /* 0x7d2f70 on the statistics block (+0xd0): granted_by_source starts 0x1c bytes in */
    GpManager::add_granted(*guest_ptr<GpStatistics>(c.arg(0)), c.arg_u32(1), c.arg_i32(2));
})
/* Evidence for validation runs: the state the previous frame left, read at each update entry (the same in native and
   compare modes), logged on every clock / continue / exhaustion change and once a minute; bounded. */
void observe(const GpManagerState &st) {
    static std::int32_t last_mode = -1, last_phase = -1, last_exhausted = -1;
    static std::uint64_t updates = 0;
    static unsigned lines = 0;
    const bool changed = st.clock_mode != last_mode || st.continue_phase != last_phase || st.exhausted != last_exhausted;
    if ((changed || (++updates % 3600) == 0) && lines < 240) {
        ++lines;
        Registry::instance().log("native.gp %s clock=%d continue=%d exhausted=%u balance=%d reserved=%d free_frames=%d countdown=%d "
                                 "record{purchased=%u consumed=%u credits=%u bonus=%u} granted=%d charged{reserved=%d clock=%d} updates=%llu",
                                 changed ? "change" : "tick", st.clock_mode, st.continue_phase, st.exhausted, st.balance, st.reserved, st.free_time_frames,
                                 st.meter_countdown, st.record.purchased_gp, st.record.consumed_gp, st.record.credits, st.record.bonus_gp,
                                 st.granted_total, st.charged_by_reason[kChargeReserved], st.charged_by_reason[kChargeClock],
                                 (unsigned long long)updates);
    }
    last_mode = st.clock_mode;
    last_phase = st.continue_phase;
    last_exhausted = st.exhausted;
}
GP_BIND(gp_update, {
    observe(*guest_ptr<GpManagerState>(c.arg(0))); /* entry state: before this frame's native (or dry) pass */
    c.return_i32(manager_at(c.arg(0)).update());
})
#undef GP_BIND

/* ---- the standalone play session (standalone_session.h): the same entry points, answered by the session ---- */
constexpr std::uint32_t kCardReadResultRva = 0x1c58698; /* 0x889970 returns it */

/* Evidence for validation runs: each replaced transition is logged the first times it happens, then counted. */
struct SessionCounters { std::uint64_t ledger = 0, clock = 0, gates = 0, cautions = 0, prices = 0, selector = 0; };
SessionCounters session_counts;
void session_note(std::uint64_t &counter, const char *what, std::uint32_t return_rva) {
    if (++counter <= 4 || counter == 100 || counter == 10000)
        Registry::instance().log("native.session %s (call %llu, return %x)", what, (unsigned long long)counter, return_rva);
}

#define SESSION_BIND(name, ...) \
    void name(GuestCall &c) { services.begin(c.state()); __VA_ARGS__; c.finish(); }
SESSION_BIND(session_update, {
    observe(*guest_ptr<GpManagerState>(c.arg(0)));
    c.return_i32(StandaloneSession(*guest_ptr<GpManagerState>(c.arg(0))).update());
})
/* purchase, resume, grant, charge, reserve, settle, refund, record: there is no GP to move */
SESSION_BIND(session_no_ledger, session_note(session_counts.ledger, "ledger operation not applied (no GP in a standalone session)", c.return_rva()))
SESSION_BIND(session_no_ledger_done, { session_note(session_counts.ledger, "record operation not applied", c.return_rva()); c.return_u64(1); })
SESSION_BIND(session_no_ledger_refused, { session_note(session_counts.ledger, "purchase/credit not taken", c.return_rva()); c.return_u64(0); })
/* start, free time, extension, halt: there is no clock */
SESSION_BIND(session_no_clock, session_note(session_counts.clock, "clock request not applied (no session clock)", c.return_rva()))
SESSION_BIND(session_free_time, {
    const std::uint32_t ret = c.return_rva();
    const std::int32_t frames = StandaloneSession(singleton()).free_time_frames(ret);
    if (find_consumer_site(0x7d3810, ret))
        session_note(session_counts.gates, frames ? "play-time gate answered: play time remains" : "play-time gate answered: session ended", ret);
    c.return_i32(frames);
})
SESSION_BIND(session_can_afford, {
    const std::uint32_t ret = c.return_rva();
    const bool site = find_consumer_site(0x7d3b10, ret) != nullptr;
    if (site) session_note(session_counts.cautions, "quest start GP caution not shown", ret);
    c.return_bool(StandaloneSession(singleton()).can_afford(c.arg_i32(0), ret));
})
SESSION_BIND(session_quest_price, {
    session_note(session_counts.prices, "quest GP price: none in a standalone session", c.return_rva());
    c.return_i32(StandaloneSession::quest_gp_price());
})
constexpr std::uint32_t kGpHudRva = 0x1c54350;  /* gp_info::GpInfo (task GP_INFO), constructed by 0x227a0 */
constexpr std::uint32_t kGpHudRequest = 0x88;   /* requested display mode, read by the HUD update 0x7cf500 */
std::uint64_t hud_requests = 0;
void session_hud_request(std::uint64_t hud, std::int32_t requested, std::uint32_t ret) {
    *guest_ptr<std::int32_t>(hud + kGpHudRequest) = StandaloneSession::hud_display_request(requested);
    if (++hud_requests <= 8 || hud_requests == 100)
        Registry::instance().log("native.session GP HUD request %d -> hidden (call %llu, return %x)", requested,
                                 (unsigned long long)hud_requests, ret);
}
SESSION_BIND(session_hud_request_m, session_hud_request(c.arg(0), c.arg_i32(1), c.return_rva()))
SESSION_BIND(session_hud_request, session_hud_request(image_address(kGpHudRva), c.arg_i32(0), c.return_rva()))
SESSION_BIND(session_card_read_result, {
    const std::uint32_t ret = c.return_rva();
    const std::uint32_t stored = *guest_ptr<std::uint32_t>(image_address(kCardReadResultRva));
    const std::uint32_t answer = StandaloneSession::card_read_result(stored, ret);
    if (answer != stored) session_note(session_counts.selector, "selector: session begins without the GP window (card result 4 -> 7)", ret);
    c.return_i32(static_cast<std::int32_t>(answer));
})
#undef SESSION_BIND

/* The member forms whose RVA the band gives separately from the wrapper are bound as both. */
const Binding kBindings[] = {
    {0x7d27e0, "GpMgr::update (vtable slot 2)", gp_update, Result::Int32},
    {0x7d2d60, "GpPurchaseRecord::add", gp_record_add, Result::Int32},
    {0x7d2e30, "GpMgr::add_purchase", gp_add_purchase_m, Result::None},
    {0x7d2e80, "gp::add_purchase", gp_add_purchase, Result::None},
    {0x7d2ea0, "GpMgr::grant_session_credit", gp_grant_session_credit_m, Result::Int32},
    {0x7d2f50, "gp::grant_session_credit", gp_grant_session_credit, Result::Int32},
    {0x7d2f70, "GpStatistics::add_granted", gp_add_granted, Result::None},
    {0x7d2f80, "gp::record_credit_use", gp_record_credit_use, Result::None},
    {0x7d31c0, "GpMgr::refund_raw", gp_refund_raw_m, Result::None},
    {0x7d3280, "GpMgr::can_meter", gp_can_meter_m, Result::Bool},
    {0x7d32e0, "GpMgr::can_meter (duplicate)", gp_can_meter_m, Result::Bool},
    {0x7d3480, "GpMgr::has_balance", gp_has_balance_m, Result::Bool},
    {0x7d3490, "gp::has_balance", gp_has_balance, Result::Bool},
    {0x7d34b0, "GpMgr::has_reserved", gp_has_reserved_m, Result::Bool},
    {0x7d34c0, "gp::has_reserved", gp_has_reserved, Result::Bool},
    {0x7d34e0, "GpMgr::allowance_after_held_credits", gp_allowance_after_held_m, Result::Int32},
    {0x7d3520, "gp::allowance_after_held_credits", gp_allowance_after_held, Result::Int32},
    {0x7d3540, "gp::balance", gp_balance, Result::Int32},
    {0x7d3560, "gp::balance_fifths", gp_balance_fifths, Result::Int32},
    {0x7d36d0, "GpMgr::statistics", gp_statistics_m, Result::Int64},
    {0x7d3700, "gp::statistics", gp_statistics, Result::Int64},
    {0x7d3750, "GpMgr::reserved", gp_reserved_m, Result::Int32},
    {0x7d3760, "gp::reserved", gp_reserved, Result::Int32},
    {0x7d3780, "GpMgr::session_allowance", gp_session_allowance_m, Result::Int32},
    {0x7d37f0, "gp::session_allowance", gp_session_allowance, Result::Int32},
    {0x7d3810, "gp::free_time_frames", gp_free_time_frames, Result::Int32},
    {0x7d3830, "gp::granted_total", gp_granted_total, Result::Int32},
    {0x7d3a60, "gp::frame_flag", gp_frame_flag, Result::Bool},
    {0x7d3ae0, "gp::halted_and_idle", gp_halted_and_idle, Result::Bool},
    {0x7d3b10, "gp::can_afford", gp_can_afford, Result::Bool},
    {0x7d3b60, "GpMgr::exhausted", gp_exhausted_m, Result::Bool},
    {0x7d3b70, "gp::exhausted", gp_exhausted, Result::Bool},
    {0x7d3b90, "gp::credit_query", gp_credit_query, Result::Bool},
    {0x7d3be0, "gp::continue_idle", gp_continue_idle, Result::Bool},
    {0x7d3c40, "GpMgr::credit_query_clear", gp_credit_query_clear, Result::Bool},
    {0x7d3c60, "gp::credit_query_clear", gp_credit_query_clear_w, Result::Bool},
    {0x7d3cd0, "gp::clock_stopped", gp_clock_stopped, Result::Bool},
    {0x7d3cf0, "gp::clock_metering", gp_clock_metering, Result::Bool},
    {0x7d3d10, "gp::clock_halted", gp_clock_halted, Result::Bool},
    {0x7d3d30, "gp::clock_free_time", gp_clock_free_time, Result::Bool},
    {0x7d3d50, "GpMgr::allowance_short", gp_allowance_short_m, Result::Bool},
    {0x7d3df0, "GpMgr::session_over", gp_session_over_m, Result::Bool},
    {0x7d3e20, "gp::session_over", gp_session_over, Result::Bool},
    {0x7d3e40, "GpMgr::charge", gp_charge_m, Result::None},
    {0x7d3ea0, "gp::charge", gp_charge, Result::None},
    {0x7d3ed0, "GpMgr::charge_raw", gp_charge_raw_m, Result::None},
    {0x7d3fb0, "GpMgr::release_reserved", gp_release_reserved_m, Result::None},
    {0x7d3fe0, "gp::release_reserved", gp_release_reserved, Result::None},
    {0x7d4000, "GpMgr::settle_reserved", gp_settle_reserved_m, Result::None},
    {0x7d4030, "gp::settle_reserved", gp_settle_reserved, Result::None},
    {0x7d4050, "GpMgr::reserve", gp_reserve_m, Result::None},
    {0x7d4080, "gp::reserve", gp_reserve, Result::None},
    {0x7d4170, "GpMgr::reset_if_stopped", gp_reset_if_stopped_m, Result::None},
    {0x7d41e0, "GpMgr::reset_record", gp_reset_record_m, Result::None},
    {0x7d4260, "gp::reset_record", gp_reset_record, Result::None},
    {0x7d4280, "gp::clear_free_time", gp_clear_free_time, Result::None},
    {0x7d42a0, "GpMgr::set_frame_flag", gp_set_frame_flag_m, Result::None},
    {0x7d42b0, "gp::set_frame_flag", gp_set_frame_flag, Result::None},
    {0x7d42d0, "GpMgr::mark_exhausted", gp_mark_exhausted_m, Result::None},
    {0x7d42e0, "gp::mark_exhausted", gp_mark_exhausted, Result::None},
    {0x7d4300, "GpMgr::stop_clock", gp_stop_clock_m, Result::None},
    {0x7d4310, "gp::stop_clock", gp_stop_clock, Result::None},
    {0x7d4330, "GpMgr::start_clock", gp_start_clock_m, Result::None},
    {0x7d4370, "gp::start_clock", gp_start_clock, Result::None},
    {0x7d4390, "GpMgr::halt_clock", gp_halt_clock_m, Result::None},
    {0x7d43a0, "gp::halt_clock", gp_halt_clock, Result::None},
    {0x7d43c0, "GpMgr::start_free_time", gp_start_free_time_m, Result::None},
    {0x7d4400, "gp::start_free_time", gp_start_free_time, Result::None},
    {0x7d4420, "GpMgr::extend_free_time", gp_extend_free_time_m, Result::None},
    {0x7d4470, "gp::extend_free_time", gp_extend_free_time, Result::None},
    {0x7d44a0, "GpMgr::set_suspended_by_caller", gp_set_suspended_by_caller_m, Result::None},
    {0x7d44b0, "gp::set_suspended_by_caller", gp_set_suspended_by_caller, Result::None},
    {0x7d44d0, "GpMgr::set_suspended_by_scene", gp_set_suspended_by_scene_m, Result::None},
    {0x7d44e0, "gp::set_suspended_by_scene", gp_set_suspended_by_scene, Result::None},
    {0x7d4500, "GpPurchaseRecord::set_from", gp_record_set_from, Result::Int32},
    {0x7d4580, "GpPurchaseRecord::load_from_backup", gp_record_load, Result::Int32},
    {0x7d4610, "GpMgr::apply_purchase", gp_apply_purchase_m, Result::None},
    {0x7d4660, "gp::apply_purchase", gp_apply_purchase, Result::None},
    {0x7d4680, "GpMgr::resume_from_backup", gp_resume_m, Result::None},
    {0x7d46d0, "gp::resume_from_backup", gp_resume, Result::None},
    {0x7d46f0, "GpPurchaseRecord::consume", gp_record_consume, Result::Int32},
};

/* The standalone session's table: kBindings with these entry points replaced (and two outside the band added). */
const Binding kSessionOverrides[] = {
    {0x7d27e0, "session: update (no clock, no continue window)", session_update, Result::Int32},
    {0x7d2d60, "session: GpPurchaseRecord::add not applied", session_no_ledger_refused, Result::Int32},
    {0x7d2e30, "session: GpMgr::add_purchase not applied", session_no_ledger, Result::None},
    {0x7d2e80, "session: gp::add_purchase not applied", session_no_ledger, Result::None},
    {0x7d2ea0, "session: GpMgr::grant_session_credit not taken", session_no_ledger_refused, Result::Int32},
    {0x7d2f50, "session: gp::grant_session_credit not taken", session_no_ledger_refused, Result::Int32},
    {0x7d2f80, "session: gp::record_credit_use not applied", session_no_ledger, Result::None},
    {0x7d31c0, "session: GpMgr::refund_raw not applied", session_no_ledger, Result::None},
    {0x7d3810, "session: gp::free_time_frames (play-time gates)", session_free_time, Result::Int32},
    {0x7d3b10, "session: gp::can_afford (quest start caution)", session_can_afford, Result::Bool},
    {0x7d3e40, "session: GpMgr::charge not applied", session_no_ledger, Result::None},
    {0x7d3ea0, "session: gp::charge not applied", session_no_ledger, Result::None},
    {0x7d3ed0, "session: GpMgr::charge_raw not applied", session_no_ledger, Result::None},
    {0x7d3fb0, "session: GpMgr::release_reserved not applied", session_no_ledger, Result::None},
    {0x7d3fe0, "session: gp::release_reserved not applied", session_no_ledger, Result::None},
    {0x7d4000, "session: GpMgr::settle_reserved not applied", session_no_ledger, Result::None},
    {0x7d4030, "session: gp::settle_reserved not applied", session_no_ledger, Result::None},
    {0x7d4050, "session: GpMgr::reserve not applied", session_no_ledger, Result::None},
    {0x7d4080, "session: gp::reserve not applied", session_no_ledger, Result::None},
    {0x7d41e0, "session: GpMgr::reset_record not applied (the arcade record is kept)", session_no_ledger, Result::None},
    {0x7d4260, "session: gp::reset_record not applied (the arcade record is kept)", session_no_ledger, Result::None},
    {0x7d4330, "session: GpMgr::start_clock not applied", session_no_clock, Result::None},
    {0x7d4370, "session: gp::start_clock not applied", session_no_clock, Result::None},
    {0x7d4390, "session: GpMgr::halt_clock not applied", session_no_clock, Result::None},
    {0x7d43a0, "session: gp::halt_clock not applied", session_no_clock, Result::None},
    {0x7d43c0, "session: GpMgr::start_free_time not applied", session_no_clock, Result::None},
    {0x7d4400, "session: gp::start_free_time not applied", session_no_clock, Result::None},
    {0x7d4420, "session: GpMgr::extend_free_time not applied", session_no_clock, Result::None},
    {0x7d4470, "session: gp::extend_free_time not applied", session_no_clock, Result::None},
    {0x7d4500, "session: GpPurchaseRecord::set_from not applied", session_no_ledger_done, Result::Int32},
    {0x7d4580, "session: GpPurchaseRecord::load_from_backup not applied", session_no_ledger_done, Result::Int32},
    {0x7d4610, "session: GpMgr::apply_purchase not applied", session_no_ledger, Result::None},
    {0x7d4660, "session: gp::apply_purchase not applied", session_no_ledger, Result::None},
    {0x7d4680, "session: GpMgr::resume_from_backup not applied", session_no_ledger, Result::None},
    {0x7d46d0, "session: gp::resume_from_backup not applied", session_no_ledger, Result::None},
    {0x7d46f0, "session: GpPurchaseRecord::consume not applied", session_no_ledger_done, Result::Int32},
    {0x7a11b0, "session: quest GP price (none)", session_quest_price, Result::Int32},
    {0x889970, "session: selector card-read result (no-purchase session start)", session_card_read_result, Result::Int32},
    {0x7d2260, "session: GpInfo display request (hidden)", session_hud_request_m, Result::None},
    {0x7d2270, "session: gp_info display request (hidden)", session_hud_request, Result::None},
};

const Binding *session_bindings(std::size_t &count) {
    static std::vector<Binding> table;
    if (table.empty()) {
        table.assign(std::begin(kBindings), std::end(kBindings));
        for (const Binding &o : kSessionOverrides) {
            bool replaced = false;
            for (Binding &b : table)
                if (b.rva == o.rva) { b = o; replaced = true; }
            if (!replaced) table.push_back(o);
        }
    }
    count = table.size();
    return table.data();
}

/* Compare-mode state: the manager's owned bytes, the backup record, the player fields the manager writes. */
struct Region { std::uint32_t rva, size; const char *name; };
const Region kRegions[] = {
    {kGpManagerRva + static_cast<std::uint32_t>(kOwnedBegin), static_cast<std::uint32_t>(kOwnedEnd - kOwnedBegin), "GpMgr+0x80"},
    {kBackupGpRecordRva, static_cast<std::uint32_t>(kPersistedBytes), "backup GP record"},
    {kPlayerRecordRva + 0x10, 0x0c, "player+0x10"},
    {kPlayerRecordRva + 0x280, 4, "player+0x280"},
    {kSessionValueRva, 4, "session value 0x1c54244"},
};

class GpSubsystem : public Subsystem {
public:
    const char *id() const override { return "gp"; }
    const Binding *bindings(std::size_t &count) const override {
        count = sizeof kBindings / sizeof *kBindings;
        return kBindings;
    }
    std::size_t state_size() const override {
        std::size_t n = 0;
        for (const Region &r : kRegions) n += r.size;
        return n;
    }
    void capture(unsigned char *out) const override {
        for (const Region &r : kRegions) {
            std::memcpy(out, guest_ptr<void>(image_address(r.rva)), r.size);
            out += r.size;
        }
    }
    void restore(const unsigned char *in) override {
        for (const Region &r : kRegions) {
            std::memcpy(guest_ptr<void>(image_address(r.rva)), in, r.size);
            in += r.size;
        }
    }
    void describe(std::size_t offset, char *out, std::size_t out_size) const override {
        for (const Region &r : kRegions) {
            if (offset < r.size) {
                std::snprintf(out, out_size, "%s+0x%zx", r.name, offset);
                return;
            }
            offset -= r.size;
        }
        std::snprintf(out, out_size, "?");
    }
    void set_dry_run(bool on) override {
        services.dry = on;
        if (on) services.dry_continue_change = false;
    }
    bool take_inconclusive() override {
        const bool v = services.inconclusive;
        services.inconclusive = false;
        return v;
    }
};

GpSubsystem subsystem;

/* The standalone session on the same entry points and guest state (native mode only: it has no translated twin). */
class SessionSubsystem final : public GpSubsystem {
public:
    const char *id() const override { return "session"; }
    const Binding *bindings(std::size_t &count) const override { return session_bindings(count); }
};

SessionSubsystem session;

} // namespace

Subsystem &gp_subsystem() { return subsystem; }
Subsystem &session_subsystem() { return session; }

} // namespace fgo::native::economy
