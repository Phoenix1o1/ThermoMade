#include "tm_dayprofile.h"

namespace tmc {

namespace {
constexpr double kMinCoverS = 20.0 * 60.0;   // a slot counts only with >= 20 of its 30 min learned
constexpr double kMinAlpha = 1.0 / 7.0;      // about one week of memory
}  // namespace

void DayProfile::clear() {
    for (int k = 0; k < kSlots; ++k) {
        d_.u[k] = 0.0f;
        d_.t_c[k] = 0.0f;
        d_.days[k] = 0;
    }
    cur_slot_ = -1;
    acc_u_s_ = acc_t_s_ = acc_s_ = span_s_ = 0.0;
}

void DayProfile::restore(const Data& d) {
    d_ = d;
    for (int k = 0; k < kSlots; ++k) {
        const float u = d_.u[k], t = d_.t_c[k];
        if (!(u >= 0.0f && u <= 1.0f) || !(t > -30.0f && t < 50.0f)) {
            d_.u[k] = 0.0f;
            d_.t_c[k] = 0.0f;
            d_.days[k] = 0;
        }
    }
    cur_slot_ = -1;
    acc_u_s_ = acc_t_s_ = acc_s_ = span_s_ = 0.0;
}

void DayProfile::commit() {
    // A slot is committed only if it was watched for its whole length (span) and learned for most
    // of it: half a slot after a boot, or a slot cut by a sensor loss, is not representative.
    if (cur_slot_ >= 0 && cur_slot_ < kSlots && acc_s_ >= kMinCoverS) {
        const double u = acc_u_s_ / acc_s_, t = acc_t_s_ / acc_s_;
        uint8_t& n = d_.days[cur_slot_];
        if (n == 0) {
            d_.u[cur_slot_] = static_cast<float>(u);
            d_.t_c[cur_slot_] = static_cast<float>(t);
        } else {
            double a = 1.0 / (static_cast<double>(n) + 1.0);
            if (a < kMinAlpha) a = kMinAlpha;
            d_.u[cur_slot_] += static_cast<float>(a * (u - d_.u[cur_slot_]));
            d_.t_c[cur_slot_] += static_cast<float>(a * (t - d_.t_c[cur_slot_]));
        }
        if (n < 255) ++n;
    }
    acc_u_s_ = acc_t_s_ = acc_s_ = span_s_ = 0.0;
}

void DayProfile::step(int slot, bool learn, double u, double t_c, double dt_s) {
    if (slot < 0 || slot >= kSlots) {   // no clock: whatever was collected is not trusted
        cur_slot_ = -1;
        acc_u_s_ = acc_t_s_ = acc_s_ = span_s_ = 0.0;
        return;
    }
    if (slot != cur_slot_) {
        // commit only a slot we saw from (nearly) its start: span covers the slot
        if (span_s_ < kMinCoverS) acc_s_ = 0.0;
        commit();
        cur_slot_ = slot;
        return;   // this step belongs to the new slot, but started before it: skip it
    }
    if (!(dt_s > 0.0) || dt_s > 120.0) return;   // a long gap (reboot, stall) is not learned
    span_s_ += dt_s;
    if (learn && u == u && t_c == t_c) {
        acc_u_s_ += u * dt_s;
        acc_t_s_ += t_c * dt_s;
        acc_s_ += dt_s;
    }
}

bool DayProfile::duty(int slot, uint8_t min_days, double* u) const {
    if (slot < 0 || slot >= kSlots || d_.days[slot] < min_days) return false;
    *u = static_cast<double>(d_.u[slot]);
    return true;
}

int DayProfile::slotsKnown(uint8_t min_days) const {
    int n = 0;
    for (int k = 0; k < kSlots; ++k) n += d_.days[k] >= min_days ? 1 : 0;
    return n;
}

}  // namespace tmc
