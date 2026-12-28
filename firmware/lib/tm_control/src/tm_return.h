// Planned return ("VIA fino a ..."): the house stays on VIA and warms up in time (docs/17 §6).
// Pure logic with injected unix time. The firmware applies the actions.
#pragma once
#include <cstdint>
#include "tm_types.h"

namespace tmc {

struct ReturnPlan {
    uint32_t at = 0;            // unix time of the arrival, 0 = none
    uint8_t lead_h = 18;        // hours of heating before it (docs/04 §5.1: 18 h, pulses only)
    uint8_t started = 0;        // 1 = heating for the return
};

enum class ReturnAct : uint8_t { None, Start, GiveUp, Dropped };

class ReturnPlanner {
public:
    static constexpr uint32_t kGiveUpS = 24u * 3600u;       // nobody came: back to VIA
    static constexpr uint32_t kMaxAheadS = 120u * 86400u;
    static constexpr uint8_t kLeadMinH = 1, kLeadMaxH = 48;

    const ReturnPlan& plan() const { return p_; }
    void restore(const ReturnPlan& p);
    // false = not in the future (or too far, or no clock).
    bool set(uint32_t at, uint32_t now, uint8_t lead_h = 0);   // lead_h 0 = keep
    void cancel() { p_.at = 0; p_.started = 0; }
    // Somebody used the thermostat by hand, or a remote request changed the mode: a running
    // return has done its job. A return that has not started yet stays.
    void touched() { if (p_.started) cancel(); }
    // Every control tick. clock_ok = false: wait (stay on VIA).
    //   Start    -> Controller::startReturn()
    //   GiveUp   -> mode VIA again
    //   Dropped  -> nothing to do: the house was not on VIA, or the time passed by more than a day
    ReturnAct step(uint32_t now, bool clock_ok, Mode mode);

private:
    ReturnPlan p_;
};

}  // namespace tmc
