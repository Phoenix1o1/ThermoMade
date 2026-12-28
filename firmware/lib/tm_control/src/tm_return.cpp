#include "tm_return.h"

namespace tmc {

void ReturnPlanner::restore(const ReturnPlan& p) {
    p_ = p;
    if (p_.lead_h < kLeadMinH || p_.lead_h > kLeadMaxH) p_.lead_h = 18;
    p_.started = p_.at != 0 && p_.started ? 1 : 0;
}

bool ReturnPlanner::set(uint32_t at, uint32_t now, uint8_t lead_h) {
    if (now == 0 || at <= now || at - now > kMaxAheadS) return false;
    if (lead_h >= kLeadMinH && lead_h <= kLeadMaxH) p_.lead_h = lead_h;
    p_.at = at;
    p_.started = 0;
    return true;
}

ReturnAct ReturnPlanner::step(uint32_t now, bool clock_ok, Mode mode) {
    if (p_.at == 0 || !clock_ok || now == 0) return ReturnAct::None;
    const bool over = now >= p_.at && now - p_.at >= kGiveUpS;
    if (p_.started) {
        if (mode != Mode::Auto) { cancel(); return ReturnAct::Dropped; }
        if (over) { cancel(); return ReturnAct::GiveUp; }
        return ReturnAct::None;
    }
    if (over) { cancel(); return ReturnAct::Dropped; }
    const uint32_t lead = p_.lead_h * 3600u;
    if (now + lead < p_.at) return ReturnAct::None;
    if (mode != Mode::Away) { cancel(); return ReturnAct::Dropped; }   // somebody is there, or OFF on purpose
    p_.started = 1;
    return ReturnAct::Start;
}

}  // namespace tmc
