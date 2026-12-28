//! The session of one player on a PC. The arcade sells the time that one plays; here there is nothing to buy, no clock and no
//! end by time (`src/native/economy/standalone_session.h` has the reasons and where each was seen). Nothing is given either:
//! the balance stays 0, nothing is charged, settled or told to a credit service, and the paid continuation stays shut. What is
//! not in `FUNCTIONS` is the game's own.
use super::{Host, IMAGE};
use crate::guest::eh::machine::{Machine, RAX, RCX, RDX};
use std::cell::Cell;

/// The object that keeps the balance and the clock, and what is read of it.
const KEEPER: u64 = IMAGE + 0x1c5_4600;
const BALANCE: u64 = 0x88;
const FREE_TIME: u64 = 0x90;
/// The player ended the session.
const ENDED: u64 = 0xb2;
/// Cleared once per image.
const IMAGE_FLAG: u64 = 0xb3;
/// The display of the balance and the clock, and what it is asked to show.
const DISPLAY: u64 = IMAGE + 0x1c5_4350;
const ASKED: u64 = 0x88;
const HIDDEN: u32 = -1i32 as u32;
/// What was read of the player's card; and who begins a session by it: without the purchase, if the player is known.
const CARD_READ: u64 = IMAGE + 0x1c5_8698;
const SELECTOR: std::ops::Range<u32> = 0x88_d661..0x88_dd9f;
const KNOWN: u32 = 4;
const NO_PURCHASE: u32 = 7;
/// Where the game asks whether there is time left to play before it lets the player do something: the place it goes on at. Each
/// only looks whether the answer is above 0.
const TIME_LEFT: [u32; 23] = [
    0x52_e1be, 0x55_38be, 0x55_7652, 0x5c_a1d7, 0x5d_c7f5, 0x5d_ca41, 0x5d_ce1e, 0x5f_f1f4, 0x60_f2be, 0x60_f327, 0x62_4fbe, 0x62_a7de, 0x84_bb0d,
    0x84_deb3, 0x85_85f0, 0x8a_401f, 0x8a_740d, 0x8b_4d7a, 0x8c_17ec, 0x8d_29be, 0x8d_973e, 0x8e_0eba, 0x93_aeaa,
];
/// Where it chooses the warning that the balance may not be enough for a paid continuation.
const CAUTION: u32 = 0x51_11b6;

#[derive(Clone, Copy)]
pub(super) enum Answer {
    Update,
    /// Nothing is moved.
    Ledger,
    /// The same, with an answer.
    LedgerDone,
    LedgerRefused,
    Clock,
    FreeTime,
    CanAfford,
    QuestPrice,
    CardRead,
    Display,
    DisplayOf,
}
use Answer::*;
pub(super) const FUNCTIONS: [(u32, &str, Answer); 40] = [
    (0x7d_27e0, "update (no clock, no continue window)", Update),
    (0x7d_2d60, "GpPurchaseRecord::add not applied", LedgerRefused),
    (0x7d_2e30, "GpMgr::add_purchase not applied", Ledger),
    (0x7d_2e80, "gp::add_purchase not applied", Ledger),
    (0x7d_2ea0, "GpMgr::grant_session_credit not taken", LedgerRefused),
    (0x7d_2f50, "gp::grant_session_credit not taken", LedgerRefused),
    (0x7d_2f80, "gp::record_credit_use not applied", Ledger),
    (0x7d_31c0, "GpMgr::refund_raw not applied", Ledger),
    (0x7d_3810, "gp::free_time_frames (play-time gates)", FreeTime),
    (0x7d_3b10, "gp::can_afford (quest start caution)", CanAfford),
    (0x7d_3e40, "GpMgr::charge not applied", Ledger),
    (0x7d_3ea0, "gp::charge not applied", Ledger),
    (0x7d_3ed0, "GpMgr::charge_raw not applied", Ledger),
    (0x7d_3fb0, "GpMgr::release_reserved not applied", Ledger),
    (0x7d_3fe0, "gp::release_reserved not applied", Ledger),
    (0x7d_4000, "GpMgr::settle_reserved not applied", Ledger),
    (0x7d_4030, "gp::settle_reserved not applied", Ledger),
    (0x7d_4050, "GpMgr::reserve not applied", Ledger),
    (0x7d_4080, "gp::reserve not applied", Ledger),
    (0x7d_41e0, "GpMgr::reset_record not applied (the arcade record is kept)", Ledger),
    (0x7d_4260, "gp::reset_record not applied (the arcade record is kept)", Ledger),
    (0x7d_4330, "GpMgr::start_clock not applied", Clock),
    (0x7d_4370, "gp::start_clock not applied", Clock),
    (0x7d_4390, "GpMgr::halt_clock not applied", Clock),
    (0x7d_43a0, "gp::halt_clock not applied", Clock),
    (0x7d_43c0, "GpMgr::start_free_time not applied", Clock),
    (0x7d_4400, "gp::start_free_time not applied", Clock),
    (0x7d_4420, "GpMgr::extend_free_time not applied", Clock),
    (0x7d_4470, "gp::extend_free_time not applied", Clock),
    (0x7d_4500, "GpPurchaseRecord::set_from not applied", LedgerDone),
    (0x7d_4580, "GpPurchaseRecord::load_from_backup not applied", LedgerDone),
    (0x7d_4610, "GpMgr::apply_purchase not applied", Ledger),
    (0x7d_4660, "gp::apply_purchase not applied", Ledger),
    (0x7d_4680, "GpMgr::resume_from_backup not applied", Ledger),
    (0x7d_46d0, "gp::resume_from_backup not applied", Ledger),
    (0x7d_46f0, "GpPurchaseRecord::consume not applied", LedgerDone),
    (0x7a_11b0, "quest GP price (none)", QuestPrice),
    (0x88_9970, "selector card-read result (no-purchase session start)", CardRead),
    (0x7d_2260, "GpInfo display request (hidden)", DisplayOf),
    (0x7d_2270, "gp_info display request (hidden)", Display),
];

/// How often each was answered: the first times are logged.
#[derive(Default)]
pub(super) struct Session {
    ledger: Cell<u64>,
    clock: Cell<u64>,
    gates: Cell<u64>,
    cautions: Cell<u64>,
    prices: Cell<u64>,
    selector: Cell<u64>,
    displays: Cell<u64>,
}
// SAFETY: `Registry::enter` comes here on the game's main thread only.
unsafe impl Sync for Session {}

impl Session {
    pub(super) fn answer(&self, answer: Answer, m: Machine, host: &Host) {
        let back = m.memory.get::<u64>(m.stack()).wrapping_sub(IMAGE) as u32;
        let count = |count: &Cell<u64>| {
            count.set(count.get() + 1);
            count.get()
        };
        let note = |counter, what: &str| {
            let n = count(counter);
            if n <= 4 || n == 100 || n == 10000 {
                host.log(format_args!("native.session {what} (call {n}, return {back:x})"));
            }
        };
        let word = |at| m.memory.get::<u32>(at);
        let give = |value: u32| m.set_general(RAX, value.into());
        let display = |object: u64, asked: u64| {
            m.memory.set(object.wrapping_add(ASKED), HIDDEN);
            let n = count(&self.displays);
            if n <= 8 || n == 100 {
                host.log(format_args!("native.session GP HUD request {} -> hidden (call {n}, return {back:x})", asked as i32));
            }
        };
        match answer {
            Update => {
                m.memory.set(m.general(RCX) + IMAGE_FLAG, 0u8);
                give(0);
            }
            Ledger => note(&self.ledger, "ledger operation not applied (no GP in a standalone session)"),
            LedgerDone => {
                note(&self.ledger, "record operation not applied");
                give(1);
            }
            LedgerRefused => {
                note(&self.ledger, "purchase/credit not taken");
                give(0);
            }
            Clock => note(&self.clock, "clock request not applied (no session clock)"),
            FreeTime if TIME_LEFT.contains(&back) => {
                let left = m.memory.get::<u8>(KEEPER + ENDED) == 0;
                note(&self.gates, if left { "play-time gate answered: play time remains" } else { "play-time gate answered: session ended" });
                give(left.into());
            }
            FreeTime => give(word(KEEPER + FREE_TIME)),
            CanAfford => {
                let caution = back == CAUTION;
                if caution {
                    note(&self.cautions, "quest start GP caution not shown");
                }
                let enough = caution || m.general(RCX) as i32 <= word(KEEPER + BALANCE) as i32;
                m.set_general(RAX, m.general(RAX) & !0xff | u64::from(enough));
            }
            QuestPrice => {
                note(&self.prices, "quest GP price: none in a standalone session");
                give(0);
            }
            CardRead => {
                let read = word(CARD_READ);
                let known = read == KNOWN && SELECTOR.contains(&back);
                if known {
                    note(&self.selector, "selector: session begins without the GP window (card result 4 -> 7)");
                }
                give(if known { NO_PURCHASE } else { read });
            }
            Display => display(DISPLAY, m.general(RCX)),
            DisplayOf => display(m.general(RCX), m.general(RDX)),
        }
    }
}
