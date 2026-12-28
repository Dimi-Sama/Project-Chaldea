/* Behaviour of the native GP manager (src/native/economy/gp_manager.h) against the original's recovered control flow.
   Every expectation below is derived from the translated functions named in the header (not from the native code). */
#include "../src/native/economy/gp_manager.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace fgo::native::economy;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)

struct FakeServices final : GpServices {
    GpPurchaseRecord backup{};
    int commits = 0;
    std::vector<std::uint32_t> settled;
    std::int32_t clock_gp = 0, credits_used = 0, kind = 0, limit = 0;
    bool kind_applies = false;
    bool enabled = true, free_play = true, flag20 = false, query48 = false, take_credit = true, service_idle = true;
    std::uint64_t held_credits = 0;
    std::int32_t game_cost = 1;
    bool printer = false, hold = false, debug = false;
    std::int32_t mode = 2, free_seconds = 600;
    std::int32_t session_value = 7;
    int window_opens = 0, session_ends = 0, display_resets = 0, take_calls = 0;
    bool window_alive = false;
    std::int32_t window_result = 0;
    struct Note { std::uint64_t listener; unsigned slot; std::int32_t amount; std::uint32_t reason; };
    std::vector<Note> notes;

    GpPurchaseRecord &backup_record() override { return backup; }
    void commit_backup() override { ++commits; }
    std::int32_t &player_clock_gp() override { return clock_gp; }
    std::int32_t &player_credits_used() override { return credits_used; }
    std::int32_t player_kind() override { return kind; }
    bool player_kind_applies() override { return kind_applies; }
    std::int32_t allowance_limit() override { return limit; }
    bool credit_player_enabled() override { return enabled; }
    std::uint64_t credit_player_credits_raw() override { return held_credits; }
    bool credit_player_free_play() override { return free_play; }
    bool credit_player_flag_20() override { return flag20; }
    std::int32_t credit_player_game_cost(std::uint32_t) override { return game_cost; }
    bool credit_player_query_48(std::uint32_t) override { return query48; }
    bool take_session_credit() override { ++take_calls; return take_credit; }
    void report_settled_credits(std::uint32_t n) override { settled.push_back(n); }
    bool credit_service_idle() override { return service_idle; }
    bool printer_busy() override { return printer; }
    bool clock_hold() override { return hold; }
    bool debug_pause() override { return debug; }
    std::int32_t game_mode() override { return mode; }
    std::int32_t calendar_free_time_seconds() override { return free_seconds; }
    std::int32_t session_value_0d4() override { return session_value; }
    void set_session_value_0d4(std::int32_t v) override { session_value = v; }
    void open_continue_window() override { ++window_opens; window_alive = true; }
    bool continue_window_alive() override { return window_alive; }
    std::int32_t continue_window_result() override { return window_result; }
    void end_play_session() override { ++session_ends; }
    void reset_gp_display() override { ++display_resets; }
    void notify_listener(std::uint64_t l, unsigned slot, std::int32_t a, std::uint32_t r) override { notes.push_back({l, slot, a, r}); }
};

static GpPurchase purchase(std::uint32_t gp, std::uint32_t bonus, std::uint32_t credits) {
    GpPurchase p{};
    p.gp = gp;
    p.bonus_gp = bonus;
    p.credits = credits;
    for (int i = 0; i < 10; ++i) p.stamp[i] = static_cast<std::uint8_t>(0xa0 + i);
    return p;
}

static void test_purchase_and_persistence() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(900, 0, 3));                       /* 0x7d4610: record = purchase, balance = bonus + purchased */
    CHECK(gp.balance() == 900);
    CHECK(gp.granted_total() == 900);
    CHECK(st.granted_by_source[kGrantPurchase] == 900);
    CHECK(io.commits == 1);
    CHECK(io.backup.purchased_gp == 900 && io.backup.credits == 3 && io.backup.consumed_gp == 0 && io.backup.bonus_gp == 0);
    CHECK(std::memcmp(io.backup.stamp, st.record.stamp, 10) == 0 && st.record.stamp[9] == 0xa9);
    CHECK(gp.can_afford(900, false) && !gp.can_afford(901, false));
}

static void test_clock_charges_one_gp_per_second() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(300, 0, 1));
    gp.start_clock();                                             /* no free time: metering, countdown 60 */
    CHECK(gp.clock_is(ClockMode::Metering) && st.meter_countdown == 60);
    for (int i = 0; i < 60; ++i) gp.update();                    /* 60 frames count down to 0 */
    CHECK(gp.balance() == 300 && st.meter_countdown == 0);
    gp.update();                                                  /* the 61st charges 1 GP and re-arms */
    CHECK(gp.balance() == 299 && st.meter_countdown == 60);
    CHECK(st.charged_by_reason[kChargeClock] == 1 && io.clock_gp == 1);
    CHECK(st.record.purchased_gp == 299 && st.record.consumed_gp == 1);
    io.printer = true;                                            /* printing a card: the clock does not run at all */
    for (int i = 0; i < 200; ++i) gp.update();
    CHECK(gp.balance() == 299 && st.meter_countdown == 60);
}

static void test_charge_while_printing() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(600, 0, 2));
    io.printer = true;
    gp.charge(5, kChargeClock);                                   /* 0x7d3e40: clock charges are skipped while printing */
    CHECK(gp.balance() == 600);
    gp.charge(5, 2);
    CHECK(gp.balance() == 595 && st.charged_by_reason[2] == 5);
}

static void test_record_settles_credits() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(900, 50, 3));
    gp.record_consume(400);                                       /* 50 bonus first, then 350 purchased: one credit settled */
    CHECK(st.record.bonus_gp == 0 && st.record.purchased_gp == 550 && st.record.consumed_gp == 50 && st.record.credits == 2);
    CHECK(io.settled.size() == 1 && io.settled[0] == 1);
    io.backup = GpPurchaseRecord{600, 150, 2, 0, {}};              /* a resume in the middle of a credit */
    gp.resume_from_backup();
    CHECK(gp.balance() == 600 && st.record_resumed == 1 && st.granted_by_source[kGrantResume] == 600);
    gp.record_consume(150);                                       /* completes the credit already reported before the resume */
    CHECK(st.record.consumed_gp == 0 && st.record.credits == 1 && st.record_resumed == 0);
    CHECK(io.settled.size() == 2 && io.settled[1] == 0);
}

static void test_exhaustion_opens_the_continue_window() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(1, 0, 0));
    gp.start_clock();
    st.meter_countdown = 0;
    gp.update();                                                  /* charges the last GP: the balance is empty */
    CHECK(gp.balance() == 0 && st.continue_phase == 1);
    gp.update();                                                  /* opens CONTINUE_WINDOW, keeps the session value */
    CHECK(io.window_opens == 1 && st.continue_phase == 2 && st.continue_saved_value == 7 && io.session_value == 0);
    gp.update();                                                  /* still open */
    CHECK(st.continue_phase == 2);
    io.window_alive = false;
    io.window_result = 1;                                         /* answered 1: the session ends */
    gp.update();
    CHECK(st.continue_phase == 0 && gp.exhausted() && io.session_ends == 1 && io.session_value == 7);

    GpManagerState st2{};
    FakeServices io2;
    io2.mode = 4;                                                 /* in game mode 4 the manager marks itself exhausted instead */
    GpManager gp2(st2, io2);
    gp2.start_clock();
    st2.meter_countdown = 0;
    gp2.update();
    CHECK(gp2.exhausted() && st2.continue_phase == 0);
}

static void test_free_time() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(300, 0, 1));
    gp.start_free_time(2);                                        /* 0x7d43c0: seconds x 60 frames */
    CHECK(gp.clock_is(ClockMode::FreeTime) && st.free_time_frames == 120);
    for (int i = 0; i < 120; ++i) gp.update();
    CHECK(st.free_time_frames == 0 && gp.clock_is(ClockMode::FreeTime));
    gp.update();                                                  /* free time over: the clock starts metering */
    CHECK(gp.clock_is(ClockMode::Metering) && gp.balance() == 300);
    gp.extend_free_time(1, false);                                /* back to free time from metering */
    CHECK(gp.clock_is(ClockMode::FreeTime) && st.free_time_frames == 60);
    gp.extend_free_time(0, false);                                /* never shortens unless forced */
    CHECK(st.free_time_frames == 60);
    gp.extend_free_time(0, true);
    CHECK(st.free_time_frames == 0);
    io.hold = true;                                               /* 0x847410 holds every clock change */
    gp.start_free_time(5);
    CHECK(st.free_time_frames == 0);
}

static void test_reserve_settle_release() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(300, 0, 1));
    st.listeners = {};                                            /* no listeners: nothing notified */
    gp.reserve(150);                                              /* a quest's cost is taken at once and held */
    CHECK(gp.balance() == 150 && gp.reserved() == 150 && st.charged_by_reason[kChargeReserved] == 150);
    gp.release_reserved(50);                                      /* part of it given back */
    CHECK(gp.balance() == 200 && gp.reserved() == 100 && st.charged_by_reason[kChargeReserved] == 100);
    gp.settle_reserved();                                         /* the rest is consumed from the record */
    CHECK(gp.reserved() == 0 && st.record.purchased_gp == 200 && st.record.consumed_gp == 100);
    gp.charge_raw(1000, 3);                                       /* never below zero */
    CHECK(gp.balance() == 0);
}

static void test_listeners_are_told() {
    GpManagerState st{};
    FakeServices io;
    std::uint64_t list[2] = {0x1111, 0x2222};
    st.listeners.first = reinterpret_cast<std::uint64_t>(&list[0]);
    st.listeners.last = reinterpret_cast<std::uint64_t>(&list[2]);
    GpManager gp(st, io);
    gp.charge_raw(3, 1);
    gp.refund_raw(2, 4);
    CHECK(io.notes.size() == 4);
    CHECK(io.notes[0].listener == 0x1111 && io.notes[0].slot == 0x08 && io.notes[0].amount == 3 && io.notes[0].reason == 1);
    CHECK(io.notes[3].listener == 0x2222 && io.notes[3].slot == 0x10 && io.notes[3].amount == 2 && io.notes[3].reason == 4);
}

static void test_stop_resets_everything_but_the_clock_flags() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    gp.apply_purchase(purchase(900, 0, 3));
    gp.start_clock();
    gp.set_suspended_by_scene(1);
    gp.stop_clock();                                              /* 0x7d4300 -> 0x7d4170 */
    CHECK(gp.clock_is(ClockMode::Stopped) && gp.balance() == 0 && st.record.purchased_gp == 0 && gp.granted_total() == 0);
    CHECK(st.granted_by_source[kGrantPurchase] == 0 && io.display_resets == 1);
    CHECK(st.suspended_by_scene == 1 && st.meter_countdown == 60); /* not part of the reset */
    CHECK(io.backup.purchased_gp == 900);                         /* the backup copy is not cleared by a stop */
    gp.reset_record();                                            /* 0x7d41e0 clears it and persists */
    CHECK(io.backup.purchased_gp == 0);
}

static void test_allowance() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    io.limit = 5;
    io.credits_used = 2;
    CHECK(gp.session_allowance() == 3);
    io.kind_applies = true;
    io.kind = 7; CHECK(gp.session_allowance() == 2);
    io.kind = 8; CHECK(gp.session_allowance() == 0);
    io.kind = 9; CHECK(gp.session_allowance() == -2);
    io.kind = 0;
    io.held_credits = 0xffff;                                     /* read as a signed 16-bit count here */
    CHECK(gp.allowance_after_held_credits() == 4);
    io.held_credits = 2;
    CHECK(gp.allowance_after_held_credits() == 1);
    CHECK(gp.can_afford(900, true) && !gp.can_afford(901, true));
    CHECK(gp.allowance_short());                                  /* 0x7d3d50: 2 held + 2 used = 4 < limit 5 */
    st.balance = 1500;
    CHECK(!gp.allowance_short());                                 /* the balance covers 300 x limit: false at once */
}

static void test_grant_session_credit() {
    GpManagerState st{};
    FakeServices io;
    GpManager gp(st, io);
    io.game_cost = 1;
    CHECK(gp.grant_session_credit());                             /* 0x7d2ea0: one credit paid -> 300 GP */
    CHECK(gp.balance() == 300 && st.record.purchased_gp == 300 && st.record.credits == 1 && io.credits_used == 1);
    io.take_credit = false;
    CHECK(!gp.grant_session_credit() && gp.balance() == 300);
    GpPurchase bad = purchase(299, 0, 1);
    CHECK(!gp.record_add(bad));                                   /* 0x7d2d60 accepts only 300 GP per credit */
    gp.add_purchase(purchase(600, 10, 2));
    CHECK(gp.balance() == 910 && st.record.purchased_gp == 900 && st.record.bonus_gp == 10 && st.granted_by_source[kGrantAddedPurchase] == 610);
}

int main() {
    test_purchase_and_persistence();
    test_clock_charges_one_gp_per_second();
    test_charge_while_printing();
    test_record_settles_credits();
    test_exhaustion_opens_the_continue_window();
    test_free_time();
    test_reserve_settle_release();
    test_listeners_are_told();
    test_stop_resets_everything_but_the_clock_flags();
    test_allowance();
    test_grant_session_credit();
    std::printf("native_gp_manager: %s (%d failure(s))\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
