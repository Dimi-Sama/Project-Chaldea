/* Native reconstruction of the GP manager: gp_manager_detail::GpMgr (RTTI), the arcade's GP ledger and session clock.
 *
 * Role in the original game:
 *   - GP (game points) are bought with credits in the GP window (buy_gp_window::BuyGPWin, 300 GP per credit) and held
 *     here as a balance plus a persistent purchase record (mirrored in the backup data, so a power cut keeps them);
 *   - while a session runs, a clock charges 1 GP per second of play (every 60 frames), after an optional free-time
 *     countdown; it does not charge while the trading-card printer is busy or while a scene suspends it;
 *   - quests reserve their GP cost and settle it later; when the balance reaches 0 the manager opens the
 *     CONTINUE_WINDOW task (the paid continuation prompt), whose answer can end the session;
 *   - about 45 game classes read it (Terminal, quest lists, summon, shops, synthesis, give-up, results, tutorial...).
 *
 * This is ARCADE ECONOMY. It is reconstructed here with the original behaviour, unchanged, as the first step of its
 * removal: one native owner whose interface (and consumer list) is explicit, so the standalone session model can
 * replace it without hunting through translated code. Nothing here grants, waives or fakes GP.
 *
 * State stays in the original guest object (singleton at image RVA 0x1c54600, constructed by the image's static
 * initialiser 0x22820): the task system owns the first 0x80 bytes (task header and vtable 0x13981b0), and translated
 * code (the tariff functions, the listener vector helpers) still shares the rest. Every external reader goes through
 * the band's functions (the only data reference to the singleton is its getter 0x7d3860), so no field is read behind
 * the native code's back.
 *
 * Confidence: offsets, arithmetic and control flow are taken from the translated code (and checked in the running game
 * by FGO_NATIVE=gp:compare); names are interpretations, marked "(name inferred)" where the evidence is indirect.
 */
#ifndef FGO_NATIVE_ECONOMY_GP_MANAGER_H
#define FGO_NATIVE_ECONOMY_GP_MANAGER_H

#include <cstddef>
#include <cstdint>

namespace fgo::native::economy {

inline constexpr std::int32_t kGpPerCredit = 300;        /* 0x7d2c10 (and its thunk 0x7d36c0) */
inline constexpr std::int32_t kFramesPerSecond = 60;      /* the clock's 0x3c */

/* The persistent purchase record: +0xb4 in the manager, and the backup copy at image RVA 0x1c15f58 (0x2c1d70 /
   0x2c1d60 return it, 0x2c1990 commits the backup). 0x1a bytes, 2-byte aligned: the manager's flag +0xce follows it. */
#pragma pack(push, 2)
struct GpPurchaseRecord {
    std::uint32_t purchased_gp;   /* +0x00 bought GP not consumed yet */
    std::uint32_t consumed_gp;    /* +0x04 GP consumed since the last whole credit was settled */
    std::uint32_t credits;        /* +0x08 credits behind the purchase that are not settled yet */
    std::uint32_t bonus_gp;       /* +0x0c GP on top of the purchase, consumed first */
    std::uint8_t stamp[10];       /* +0x10 opaque value of the purchase (built by 0x2406b0 = zero fill); kept, not read */
};
inline constexpr std::size_t kPersistedBytes = 0x1a;
static_assert(offsetof(GpPurchaseRecord, stamp) == 0x10 && sizeof(GpPurchaseRecord) == kPersistedBytes, "record layout");

/* What the GP window passes to a purchase (built by 0x7d2ba0 in BuyGPWin 0x879c10). */
struct GpPurchase {
    std::uint32_t gp;
    std::uint32_t bonus_gp;
    std::uint32_t credits;
    std::uint8_t stamp[10];
};
#pragma pack(pop)
static_assert(offsetof(GpPurchase, stamp) == 0x0c && sizeof(GpPurchase) == 0x16, "purchase layout");

enum class ClockMode : std::int32_t {
    Stopped = 0,    /* no session clock (also the condition for resetIfStopped) */
    Metering = 1,   /* 1 GP per second */
    FreeTime = 2,   /* counting down free time before metering */
    Halted = 3,     /* stopped by the game (0x7d4390), e.g. at the end of a session (name inferred) */
};

enum class ContinuePhase : std::int32_t {
    None = 0,
    Open = 1,       /* balance exhausted: open CONTINUE_WINDOW (0x7c9620) on the next update */
    Waiting = 2,    /* the window's task (0x1c53cd0) is alive */
    Finished = 3,   /* update reports 1 (task done) */
};

/* Charge reasons index chargedByReason[]; reason 1 is the clock (and is also added to the player's record +0x280). */
enum : std::uint32_t { kChargeReserved = 0, kChargeClock = 1, kChargeReasons = 7 };
/* Grant sources index grantedBySource[]. */
enum : std::uint32_t { kGrantPurchase = 0, kGrantResume = 1, kGrantSessionCredit = 2, kGrantAddedPurchase = 3, kGrantSources = 4 };

struct GuestVector { std::uint64_t first, last, end; };   /* MSVC std::vector<T*> */

/* The guest object (0x108 bytes allocated by the image; the native code owns +0x80 .. +0x104). */
struct GpManagerState {
    std::uint8_t task_header[0x80];          /* task system: vtable, links, name; not touched here */
    std::int32_t continue_phase;             /* +0x80 ContinuePhase */
    std::int32_t clock_mode;                 /* +0x84 ClockMode */
    std::int32_t balance;                    /* +0x88 current GP */
    std::int32_t reserved;                   /* +0x8c GP reserved by quests (charged, settled later) */
    std::int32_t free_time_frames;           /* +0x90 */
    std::int32_t meter_countdown;            /* +0x94 frames until the next clock charge */
    GuestVector listeners;                   /* +0x98 objects told about charges (vtable +0x08) and refunds (+0x10) */
    std::uint8_t suspended_by_scene;         /* +0xb0 set by 0x7d44e0 (name inferred) */
    std::uint8_t suspended_by_caller;        /* +0xb1 set by 0x7d44b0 (name inferred) */
    std::uint8_t exhausted;                  /* +0xb2 GP ran out and the continue window ended the session */
    std::uint8_t frame_flag;                 /* +0xb3 cleared by every update, set by 0x7d42b0 (read by the GP HUD) */
    GpPurchaseRecord record;                 /* +0xb4 .. +0xcd */
    std::uint8_t record_resumed;             /* +0xce the record was resumed with consumption in progress */
    std::uint8_t pad_cf;
    std::int32_t charged_by_reason[kChargeReasons];  /* +0xd0 */
    std::int32_t granted_by_source[kGrantSources];   /* +0xec */
    std::int32_t continue_saved_value;       /* +0xfc the session value 0x1c54244 while the continue window is open */
    std::int32_t granted_total;              /* +0x100 */
};
static_assert(offsetof(GpManagerState, continue_phase) == 0x80, "layout");
static_assert(offsetof(GpManagerState, listeners) == 0x98, "layout");
static_assert(offsetof(GpManagerState, suspended_by_scene) == 0xb0, "layout");
static_assert(offsetof(GpManagerState, record) == 0xb4, "layout");
static_assert(offsetof(GpManagerState, record_resumed) == 0xce, "layout");
static_assert(offsetof(GpManagerState, charged_by_reason) == 0xd0, "layout");
static_assert(offsetof(GpManagerState, granted_by_source) == 0xec, "layout");
static_assert(offsetof(GpManagerState, continue_saved_value) == 0xfc, "layout");
static_assert(offsetof(GpManagerState, granted_total) == 0x100, "layout");
inline constexpr std::size_t kOwnedBegin = 0x80, kOwnedEnd = 0x104;

/* The 0x2c-byte statistics block copied out by 0x7d36d0. */
struct GpStatistics { std::int32_t charged_by_reason[kChargeReasons]; std::int32_t granted_by_source[kGrantSources]; };
static_assert(sizeof(GpStatistics) == 0x2c, "statistics layout");

/* Systems the GP manager uses that are still translated (or arcade services). Each method names its original. */
class GpServices {
public:
    virtual ~GpServices() = default;
    /* persistence (backup data) */
    virtual GpPurchaseRecord &backup_record() = 0;                     /* 0x2c1d70 / 0x2c1d60 */
    virtual void commit_backup() = 0;                                  /* 0x2c1990 */
    /* player record (0xb878c0 = image RVA 0x1c92b10): +0x280 GP charged by the clock; +0x10 kind, +0x14 credits used,
       +0x1a kind applies (the play allowance of 0x7d3780 / 0x7d3d50) */
    virtual std::int32_t &player_clock_gp() = 0;
    virtual std::int32_t &player_credits_used() = 0;
    virtual std::int32_t player_kind() = 0;
    virtual bool player_kind_applies() = 0;
    virtual std::int32_t allowance_limit() = 0;                        /* 0xe46880(0xe46470()): backup counters, min of two */
    /* the cabinet's credit unit: credit manager 0x250c20, player 0 (vtable +0x40(0)), app_am_credit_detail::CreditPlayer */
    virtual bool credit_player_enabled() = 0;                          /* +0x08 */
    virtual std::uint64_t credit_player_credits_raw() = 0;             /* +0x18; callers read 32 or 16 bits of RAX */
    virtual bool credit_player_free_play() = 0;                        /* +0x28 isFreePlay */
    virtual bool credit_player_flag_20() = 0;                          /* +0x38 (byte +0x20 of the player; name not recovered) */
    virtual std::int32_t credit_player_game_cost(std::uint32_t index_and_count) = 0;  /* +0x40 */
    virtual bool credit_player_query_48(std::uint32_t index_and_count) = 0;          /* +0x48 (0x7d3b90) */
    virtual bool take_session_credit() = 0;                            /* 0x7c7650: pays one credit of game cost 3 */
    virtual void report_settled_credits(std::uint32_t credits) = 0;    /* 0x7c75a0 */
    virtual bool credit_service_idle() = 0;                            /* 0x7c7610 */
    /* clock conditions */
    virtual bool printer_busy() = 0;                                   /* 0xde1080 (MultiPrinterManager +0x80) vtable +0x48 */
    virtual bool clock_hold() = 0;                                     /* 0x847410: object 4 (0x842c10) in state 2; meaning not recovered */
    virtual bool debug_pause() = 0;                                    /* bit 0 of image byte 0x1f15ef2 (debug flags) */
    virtual std::int32_t game_mode() = 0;                              /* 0x27e9e0 */
    virtual std::int32_t calendar_free_time_seconds() = 0;             /* 0x9cdfe0 (calendar 0x1c7afd0) +0x30 */
    /* the continue window (paid continuation) and the play session */
    virtual std::int32_t session_value_0d4() = 0;                      /* 0x7cef40 */
    virtual void set_session_value_0d4(std::int32_t value) = 0;        /* 0x7cf230 */
    virtual void open_continue_window() = 0;                           /* 0x7c9640 -> 0x7c9620 task "CONTINUE_WINDOW" */
    virtual bool continue_window_alive() = 0;                          /* 0x7c9690 */
    virtual std::int32_t continue_window_result() = 0;                 /* 0x7c9680 */
    virtual void end_play_session() = 0;                               /* 0x7cf210 */
    virtual void reset_gp_display() = 0;                               /* 0x7d20d0 (GP HUD state 0x1c54350) */
    /* listeners: listener->vtable[slot](listener, &change), change = {int32 amount, uint32 reason} */
    virtual void notify_listener(std::uint64_t listener, unsigned vtable_offset, std::int32_t amount, std::uint32_t reason) = 0;
};

/* The ledger and clock, on one GpManagerState. Method names follow the recovered behaviour; each lists its original. */
class GpManager {
public:
    GpManager(GpManagerState &state, GpServices &services) : s_(state), io_(services) {}

    /* --- queries --- */
    std::int32_t balance() const { return s_.balance; }                                  /* 0x7d3540 */
    std::int32_t balance_fifths() const { return s_.balance / 5; }                       /* 0x7d3560 (name inferred) */
    bool has_balance() const { return s_.balance > 0; }                                  /* 0x7d3480 / 0x7d3490 */
    std::int32_t reserved() const { return s_.reserved; }                                /* 0x7d3750 / 0x7d3760 */
    bool has_reserved() const { return s_.reserved > 0; }                                /* 0x7d34b0 / 0x7d34c0 */
    std::int32_t free_time_frames() const { return s_.free_time_frames; }                /* 0x7d3810 */
    std::int32_t granted_total() const { return s_.granted_total; }                      /* 0x7d3830 */
    bool frame_flag() const { return s_.frame_flag != 0; }                               /* 0x7d3a60 */
    bool exhausted() const { return s_.exhausted != 0; }                                 /* 0x7d3b60 / 0x7d3b70 */
    bool continue_idle() const { return s_.continue_phase == 0; }                        /* 0x7d3be0 */
    bool halted_and_idle() const { return s_.clock_mode == 3 && s_.continue_phase == 0; }/* 0x7d3ae0 */
    bool clock_is(ClockMode mode) const { return s_.clock_mode == static_cast<std::int32_t>(mode); } /* 0x7d3cd0/ae0/b20/b00 */
    GpStatistics statistics() const;                                                     /* 0x7d36d0 / 0x7d3700 */
    std::int32_t session_allowance();                                                    /* 0x7d3780 / 0x7d37f0 */
    std::int32_t allowance_after_held_credits();                                         /* 0x7d34e0 / 0x7d3520 */
    bool can_afford(std::int32_t cost, bool count_allowance);                            /* 0x7d3b10 */
    bool allowance_short();                                                              /* 0x7d3d50 (name inferred) */
    bool session_over();                                                                 /* 0x7d3df0 / 0x7d3e20 (name inferred) */
    bool credit_query_clear();                                                           /* 0x7d3b90 negated: 0x7d3c40 / 0x7d3c60 */
    bool credit_query();                                                                 /* 0x7d3b90 */
    bool can_meter();                                                                    /* 0x7d3280 / 0x7d32e0 */

    /* --- ledger --- */
    void charge(std::int32_t amount, std::uint32_t reason);       /* 0x7d3e40 / 0x7d3ea0: skips clock charges while printing */
    void charge_raw(std::int32_t amount, std::uint32_t reason);   /* 0x7d3ed0 */
    void refund_raw(std::int32_t amount, std::uint32_t reason);   /* 0x7d31c0 */
    void reserve(std::int32_t amount);                            /* 0x7d4050 / 0x7d4080 */
    void release_reserved(std::int32_t amount);                   /* 0x7d3fb0 / 0x7d3fe0 */
    void settle_reserved();                                       /* 0x7d4000 / 0x7d4030 */
    void apply_purchase(const GpPurchase &purchase);              /* 0x7d4610 / 0x7d4660 */
    void resume_from_backup();                                    /* 0x7d4680 / 0x7d46d0 */
    bool grant_session_credit();                                  /* 0x7d2ea0 / 0x7d2f50 */
    void add_purchase(const GpPurchase &purchase);                /* 0x7d2e30 / 0x7d2e80 */
    void reset_record();                                          /* 0x7d41e0 / 0x7d4260 */
    void record_credit_use();                                     /* 0x7d2f80 */

    /* --- record (+0xb4) --- */
    void record_set_from(const GpPurchase &purchase);             /* 0x7d4500 */
    void record_load_from_backup();                               /* 0x7d4580 */
    void record_consume(std::uint32_t amount);                    /* 0x7d46f0 */
    bool record_add(const GpPurchase &purchase);                  /* 0x7d2d60 */

    /* --- clock --- */
    void start_clock();                                           /* 0x7d4330 / 0x7d4370 */
    void halt_clock() { s_.clock_mode = 3; }                      /* 0x7d4390 / 0x7d43a0 */
    void stop_clock();                                            /* 0x7d4300 / 0x7d4310 */
    void reset_if_stopped();                                      /* 0x7d4170 */
    void start_free_time(std::int32_t seconds);                   /* 0x7d43c0 / 0x7d4400 */
    void extend_free_time(std::int32_t seconds, bool force);      /* 0x7d4420 / 0x7d4470 */
    void clear_free_time() { s_.free_time_frames = 0; }           /* 0x7d4280 */
    void set_frame_flag() { s_.frame_flag = 1; }                  /* 0x7d42a0 / 0x7d42b0 */
    void mark_exhausted() { s_.exhausted = 1; }                   /* 0x7d42d0 / 0x7d42e0 */
    void set_suspended_by_caller(std::uint8_t v) { s_.suspended_by_caller = v; }  /* 0x7d44a0 / 0x7d44b0 */
    void set_suspended_by_scene(std::uint8_t v) { s_.suspended_by_scene = v; }    /* 0x7d44d0 / 0x7d44e0 */
    static void add_granted(GpStatistics &stats, std::uint32_t source, std::int32_t amount); /* 0x7d2f70 on +0xd0 */

    /* --- per-frame task update (vtable slot 2) --- */
    std::int32_t update();                                        /* 0x7d27e0 */

private:
    void persist_record();   /* copy kPersistedBytes into the backup record, commit */
    void notify(unsigned vtable_offset, std::int32_t amount, std::uint32_t reason);
    GpStatistics &stats() { return *reinterpret_cast<GpStatistics *>(&s_.charged_by_reason[0]); }

    GpManagerState &s_;
    GpServices &io_;
};

} // namespace fgo::native::economy

#endif
