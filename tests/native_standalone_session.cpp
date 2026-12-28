/* The standalone play session (src/native/economy/standalone_session.h): its answers, and that it moves no GP and runs
   no clock. The call-site expectations come from the disassembly. */
#include "../src/native/economy/standalone_session.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

using namespace fgo::native::economy;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); } } while (0)

int main() {
    GpManagerState st;
    std::memset(&st, 0, sizeof st);

    /* update: no clock and no continue window, whatever was left in the state; only the per-frame flag is cleared */
    st.frame_flag = 1;
    st.clock_mode = 1;
    st.meter_countdown = 0;
    st.balance = 0;
    StandaloneSession session(st);
    for (int i = 0; i < 1000; ++i) CHECK(session.update() == 0);
    CHECK(st.frame_flag == 0);
    CHECK(st.continue_phase == 0 && st.exhausted == 0 && st.balance == 0 && st.clock_mode == 1 && st.meter_countdown == 0);
    st.clock_mode = 0;

    /* play-time gates: 1 at the listed sites (quest start 0x5c8cc0, Terminal 0x93a910, summon 0x8bf490), the real value
       elsewhere (the GP HUD's countdown 0x7d1790 returns to 0x7d181e, quest info 0x517040 to 0x517635) */
    CHECK(session.free_time_frames(0x5ca1d7) == 1);
    CHECK(session.free_time_frames(0x93aeaa) == 1);
    CHECK(session.free_time_frames(0x8c17ec) == 1);
    CHECK(session.free_time_frames(0x8585f0) == 1);   /* 0x858580: call at 0x8585eb, returns to 0x8585f0 */
    CHECK(session.free_time_frames(0x8585eb) == 0);
    CHECK(session.free_time_frames(0x7d181e) == 0);
    CHECK(session.free_time_frames(0x517635) == 0);
    st.free_time_frames = 600;
    CHECK(session.free_time_frames(0x7d181e) == 600);
    st.free_time_frames = 0;

    /* the gates follow the session state: after the original give-up marks the session ended, they refuse */
    CHECK(session.play_time_remains());
    st.exhausted = 1;
    CHECK(!session.play_time_remains());
    CHECK(session.free_time_frames(0x5ca1d7) == 0 && session.free_time_frames(0x93aeaa) == 0);
    st.exhausted = 0;   /* the original stop/reset (0x7d4170) clears it for the next session */
    CHECK(session.free_time_frames(0x5ca1d7) == 1);

    /* the GP HUD: every display request is the HUD's own hidden state */
    for (std::int32_t m : {-1, 0, 1, 2, 3, 4}) CHECK(StandaloneSession::hud_display_request(m) == -1);

    /* can_afford: the quest start caution is not shown; the paid continuation keeps the original rule on the empty balance */
    CHECK(session.can_afford(450, 0x5111b6));
    CHECK(!session.can_afford(150, 0x730934));   /* continue caution (0x7308c0): 2 x continue price */
    CHECK(!session.can_afford(150, 0x730e33));   /* continue button (0x7308c0) */
    CHECK(session.can_afford(0, 0x730e33));      /* a free continuation of the original's own (price 0) stays possible */

    /* selector: the existing player's session starts on the no-purchase branch; other callers and results unchanged */
    CHECK(StandaloneSession::card_read_result(4, 0x88d660 + 0x50) == 7);
    CHECK(StandaloneSession::card_read_result(4, 0x88dd9e) == 7);
    CHECK(StandaloneSession::card_read_result(4, 0x88d660) == 4);     /* not a call site inside the selector */
    CHECK(StandaloneSession::card_read_result(4, 0x88dd9f) == 4);
    CHECK(StandaloneSession::card_read_result(4, 0x5754d0) == 4);     /* 0x5754c0, outside the selector */
    CHECK(StandaloneSession::card_read_result(4, 0x87ed90) == 4);     /* 0x87ed60 */
    for (std::uint32_t r : {0u, 1u, 3u, 5u, 6u, 7u, 8u}) CHECK(StandaloneSession::card_read_result(r, 0x88d715) == r);

    CHECK(StandaloneSession::quest_gp_price() == 0);

    /* the site table: one entry per call site, known getters, each return address after its function's entry */
    std::size_t n = 0;
    const ConsumerSite *sites = consumer_sites(n);
    std::set<std::uint32_t> seen;
    unsigned gates = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const ConsumerSite &s = sites[i];
        CHECK(seen.insert(s.return_rva).second);
        CHECK(s.getter_rva == 0x7d3810 || s.getter_rva == 0x7d3b10);
        CHECK((s.getter_rva == 0x7d3810) == (s.answer == SiteAnswer::PlayTimeRemains));
        CHECK(s.return_rva > s.consumer_rva && s.return_rva < s.consumer_rva + 0x6000);
        CHECK(find_consumer_site(s.getter_rva, s.return_rva) == &s);
        CHECK(find_consumer_site(s.getter_rva == 0x7d3810 ? 0x7d3b10 : 0x7d3810, s.return_rva) == nullptr);
        gates += s.answer == SiteAnswer::PlayTimeRemains;
    }
    CHECK(gates == 23 && n == 24);

    /* configuration: standalone unless FGO_SESSION=arcade (read once per process) */
    const char *e = std::getenv("FGO_SESSION");
    CHECK(configured_session_model() == (e && !std::strcmp(e, "arcade") ? SessionModel::Arcade : SessionModel::Standalone));
    CHECK(!std::strcmp(session_model_name(SessionModel::Standalone), "standalone"));

    std::printf("native_standalone_session: %s (%d failure(s))\n", failures ? "FAIL" : "ok", failures);
    return failures ? 1 : 0;
}
