/* The standalone play session (standalone_session.h): configuration and the consumer call sites it answers.
 *
 * Every site below was taken from the disassembly of its function (reverse/fgoac/recomp/solo/asm, listed with the
 * instructions that consume the result): at each PlayTimeRemains site
 * the free-time value is used only by `TEST EAX,EAX` and a conditional jump (or CMOV), after the balance was tested the
 * same way, so the answer cannot reach a display or a stored value. */
#include "standalone_session.h"

#include <cstdlib>
#include <cstring>

namespace fgo::native::economy {

namespace {
constexpr std::uint32_t kFreeTime = 0x7d3810, kCanAfford = 0x7d3b10;
constexpr SiteAnswer kGate = SiteAnswer::PlayTimeRemains;

const ConsumerSite kSites[] = {
    {0x52e1be, kFreeTime, 0x52e050, kGate, "present receipt (expired reward check)"},
    {0x5538be, kFreeTime, 0x5537b0, kGate, "menu::present_box::SelPresentBox"},
    {0x557652, kFreeTime, 0x557570, kGate, "present receipt confirmation"},
    {0x5ca1d7, kFreeTime, 0x5c8cc0, kGate, "quest start (state 0x15)"},
    {0x5dc7f5, kFreeTime, 0x5dc7b0, kGate, "quest menu action"},
    {0x5dca41, kFreeTime, 0x5dc9f0, kGate, "quest menu action"},
    {0x5dce1e, kFreeTime, 0x5dcdc0, kGate, "quest menu action"},
    {0x5ff1f4, kFreeTime, 0x5ff1d0, kGate, "menu availability"},
    {0x60f2be, kFreeTime, 0x60efd0, kGate, "menu action"},
    {0x60f327, kFreeTime, 0x60efd0, kGate, "menu action"},
    {0x624fbe, kFreeTime, 0x624ee0, kGate, "menu::syn_cos::SelSynthesisCostume::Impl"},
    {0x62a7de, kFreeTime, 0x62a700, kGate, "menu::syn_pal::SelSynthesisPalingenesis::Impl"},
    {0x84bb0d, kFreeTime, 0x84ac20, kGate, "currency window"},
    {0x84deb3, kFreeTime, 0x84de90, kGate, "menu action"},
    {0x8585f0, kFreeTime, 0x858580, kGate, "GP watch (halts the clock when free time is over)"},
    {0x8a401f, kFreeTime, 0x8a3f50, kGate, "event menu"},
    {0x8a740d, kFreeTime, 0x8a73e0, kGate, "menu action"},
    {0x8b4d7a, kFreeTime, 0x8b4cf0, kGate, "menu::quest_spot::SelQuestSpot"},
    {0x8c17ec, kFreeTime, 0x8bf490, kGate, "menu::summon::SelSummon"},
    {0x8d29be, kFreeTime, 0x8d28e0, kGate, "menu::syn_asc::SelSynthesisAscension::Impl"},
    {0x8d973e, kFreeTime, 0x8d9660, kGate, "menu::syn_skill::SelSynthesisSkill::Impl"},
    {0x8e0eba, kFreeTime, 0x8e0dd0, kGate, "menu::syn_svt::SelSynthesisSvt::Impl"},
    {0x93aeaa, kFreeTime, 0x93a910, kGate, "menu::terminal::SelTerminal"},
    {0x5111b6, kCanAfford, 0x5110f0, SiteAnswer::NoGpCaution, "quest start panel GP caution text"},
};
} // namespace

SessionModel configured_session_model() {
    static int model = -1;
    if (model < 0) {
        const char *e = std::getenv("FGO_SESSION");
        model = e && !std::strcmp(e, "arcade") ? 0 : 1;
    }
    return model ? SessionModel::Standalone : SessionModel::Arcade;
}

const char *session_model_name(SessionModel model) { return model == SessionModel::Standalone ? "standalone" : "arcade"; }

const ConsumerSite *consumer_sites(std::size_t &count) {
    count = sizeof kSites / sizeof *kSites;
    return kSites;
}

const ConsumerSite *find_consumer_site(std::uint32_t getter_rva, std::uint32_t return_rva) {
    for (const ConsumerSite &site : kSites)
        if (site.return_rva == return_rva && site.getter_rva == getter_rva) return &site;
    return nullptr;
}

} // namespace fgo::native::economy
