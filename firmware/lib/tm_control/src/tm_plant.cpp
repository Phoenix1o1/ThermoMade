#include "tm_plant.h"
#include <cmath>

namespace tmc {

namespace {
constexpr double kCpWater = 4186.0;   // J/kgK (1 L = 1 kg)
}

Plant::Plant(const PlantParams& p) : p_(p) {
    n_ = p_.n_seg < 1 ? 1 : (p_.n_seg > kMaxSeg ? kMaxSeg : p_.n_seg);
    if (!(p_.max_step_s > 0.0)) p_.max_step_s = 5.0;
    reset(20.0, 0.0);
}

void Plant::reset(double t_air_c, double t_out_c) {
    ta_ = ts_ = t_air_c;
    tm_ = (p_.ua_air_mass * t_air_c + p_.ua_mass_out * t_out_c) / (p_.ua_air_mass + p_.ua_mass_out);
    for (int i = 0; i < n_; ++i) seg_[i] = t_air_c;
    p_emit_ = 0.0;
    cmd_ = open_ = false;
    since_cmd_s_ = 0.0;
    open_s_ = heat_j_ = t_s_ = 0.0;
}

void Plant::step(double dt_s, bool valve_cmd, double t_out_c) {
    if (!(dt_s > 0.0)) return;
    while (dt_s > 1e-9) {
        const double dt = dt_s < p_.max_step_s ? dt_s : p_.max_step_s;
        substep(dt, valve_cmd, t_out_c);
        dt_s -= dt;
    }
}

void Plant::substep(double dt, bool cmd, double t_out_c) {
    // sensor first, on the air temperature of the previous step (as thermal_sim.py)
    ts_ += dt / p_.sensor_tau_s * (ta_ - ts_);

    // valve: the physical position follows a command once it has been held for the stroke time
    if (cmd != cmd_) {
        cmd_ = cmd;
        since_cmd_s_ = 0.0;
    }
    if (since_cmd_s_ >= p_.valve_delay_s) open_ = cmd_;
    since_cmd_s_ += dt;

    // radiator circuit: segments in series, hot water enters the first one while open
    const double c_seg = (p_.rad_water_l * kCpWater + p_.rad_metal_kjk * 1000.0) / n_;
    const double mcp = p_.flow_lpm / 60.0 * kCpWater;
    const double p50 = p_.rad_p50_w / n_;
    double t_in = p_.t_supply_c;
    double p_emit = 0.0;
    for (int i = 0; i < n_; ++i) {
        const double q_flow = open_ ? mcp * (t_in - seg_[i]) : 0.0;
        const double d = seg_[i] - ta_;
        const double q_emit = d > 0.0 ? p50 * std::pow(d / 50.0, p_.rad_n) : 0.0;
        t_in = seg_[i];
        seg_[i] += dt * (q_flow - q_emit) / c_seg;
        p_emit += q_emit;
    }
    p_emit_ = p_emit;

    // building
    const double q_am = p_.ua_air_mass * (ta_ - tm_);
    ta_ += dt * (p_emit + p_.gains_w - q_am - p_.ua_air_out * (ta_ - t_out_c)) / (p_.c_air_kjk * 1000.0);
    tm_ += dt * (q_am - p_.ua_mass_out * (tm_ - t_out_c)) / (p_.c_mass_kjk * 1000.0);

    if (open_) open_s_ += dt;
    heat_j_ += p_emit * dt;
    t_s_ += dt;
}

}  // namespace tmc
