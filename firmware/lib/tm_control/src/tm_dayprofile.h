// TermoMade control library — the learned "sample day" (docs/04 §6.2).
// For each half hour of the day it learns, while the controller runs normally (fresh sensor,
// closed loop, Comfort/Night band), the mean demand u and the mean room temperature. Each new day
// moves the slot towards the new mean (EMA, about one week of memory). After `min_days` days on a
// slot, LIMP uses it: with no thermometer at all, the valve then follows the house's usual rhythm
// (more in the morning recovery, less in the afternoon) instead of one flat duty.
// Pure C++, injected time, no heap: persisted by the firmware as a blob (Data is trivially copyable).
#pragma once
#include <cstdint>

namespace tmc {

class DayProfile {
public:
    static constexpr int kSlots = 48;          // 30-minute slots
    static constexpr uint16_t kVersion = 1;

    struct Data {
        float u[kSlots];         // mean demand of the slot
        float t_c[kSlots];       // mean control temperature of the slot
        uint8_t days[kSlots];    // days learned (saturates at 255)
    };

    DayProfile() { clear(); }
    void clear();

    // Called on every controller step. learn = conditions are normal (see Controller::update).
    // slot = minute_of_day / 30 (or < 0 if the time is unknown: nothing learned, slot closed).
    void step(int slot, bool learn, double u, double t_c, double dt_s);

    // Demand to use for a slot: false if this slot is not learned enough.
    bool duty(int slot, uint8_t min_days, double* u) const;
    // How many slots have >= min_days (48 = the whole day is known).
    int slotsKnown(uint8_t min_days) const;

    const Data& data() const { return d_; }
    void restore(const Data& d);   // values out of range are cleared slot by slot

private:
    void commit();

    Data d_;
    int cur_slot_ = -1;
    double acc_u_s_ = 0.0, acc_t_s_ = 0.0, acc_s_ = 0.0, span_s_ = 0.0;
};

}  // namespace tmc
