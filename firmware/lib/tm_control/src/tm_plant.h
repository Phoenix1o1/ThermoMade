// TermoMade — simulated apartment (radiators + room), for bench tests of the real firmware.
// Same model and defaults as tools/sim/thermal_sim.py (PLANT, simulate()):
//   radiators: the apartment circuit as n_seg well-mixed segments in series (plug flow),
//              hot water at t_supply while the valve is physically open
//   building : air node <-> mass node <-> outdoor, plus internal gains
//   valve    : follows the command after valve_delay_s (actuator stroke)
//   sensor   : first-order lag (tau 120 s), no noise
// Pure C++, no Arduino: unit-tested natively (test_plant), matched against the Python model.
#pragma once
#include <cstdint>

namespace tmc {

struct PlantParams {
    double t_supply_c = 75.0;      // hot water from the central plant
    double flow_lpm = 10.0;        // through the apartment while open
    double rad_water_l = 30.0;     // water in radiators + piping (fill time = 3 min)
    double rad_metal_kjk = 70.0;   // radiator metal
    double rad_p50_w = 8000.0;     // total output at dT = 50 K
    double rad_n = 1.3;            // radiator exponent
    int n_seg = 8;                 // plug-flow segments (1..16)
    double c_air_kjk = 2000.0;     // air + furniture + internal surfaces
    double c_mass_kjk = 30000.0;   // building mass
    double ua_air_mass = 2500.0;   // W/K
    double ua_mass_out = 110.0;    // W/K, envelope
    double ua_air_out = 60.0;      // W/K, ventilation
    double gains_w = 200.0;        // people + appliances
    double valve_delay_s = 30.0;   // actuator stroke
    double sensor_tau_s = 120.0;   // room sensor lag
    double max_step_s = 5.0;       // internal integration step
};

class Plant {
public:
    static constexpr int kMaxSeg = 16;

    explicit Plant(const PlantParams& p = PlantParams{});

    // Start with the air at t_air_c, the walls in steady state for t_out_c (as thermal_sim.py),
    // radiators cold (at air temperature), valve closed.
    void reset(double t_air_c, double t_out_c);

    // Advance by dt_s (split into steps of at most max_step_s). valve_cmd = relay state.
    void step(double dt_s, bool valve_cmd, double t_out_c);

    double airC() const { return ta_; }
    double massC() const { return tm_; }
    double sensorC() const { return ts_; }       // what a room sensor would read
    double returnC() const { return seg_[n_ - 1]; }
    double powerW() const { return p_emit_; }    // radiator output, last step
    bool valveOpen() const { return open_; }     // physically open (after the stroke delay)
    double openS() const { return open_s_; }     // physically open time since reset (billed)
    double heatKWh() const { return heat_j_ / 3.6e6; }
    double elapsedS() const { return t_s_; }

private:
    void substep(double dt, bool cmd, double t_out_c);

    PlantParams p_;
    int n_ = 8;
    double seg_[kMaxSeg] = {};
    double ta_ = 20.0, tm_ = 20.0, ts_ = 20.0;
    double p_emit_ = 0.0;
    bool cmd_ = false, open_ = false;
    double since_cmd_s_ = 0.0;
    double open_s_ = 0.0, heat_j_ = 0.0, t_s_ = 0.0;
};

}  // namespace tmc
