#include "sim.h"
#include <cmath>
#include "tm_plant.h"

namespace {
constexpr uint32_t kReportMs = 30000;       // like the room node
constexpr uint32_t kRealStaleMs = 300000;   // REAL mode: older than this -> synthetic outdoor
constexpr double kSynthMeanC = -2.0, kSynthAmpK = 5.0;
constexpr double kMaxStepS = 10.0;          // a stalled task must not make the model jump

tmc::Plant g_plant;
bool g_active = false;
SimAmbient g_ambient = SimAmbient::Real;
double g_offset_k = -20.0;
uint32_t g_last_ms = 0, g_start_ms = 0, g_next_report_ms = 0;
double g_out_c = kSynthMeanC;
bool g_fallback = false;

bool g_real_ok = false;
double g_real_c = 0.0, g_real_rh = -1.0;
uint32_t g_real_ms = 0;

bool realFresh(uint32_t now_ms) { return g_real_ok && now_ms - g_real_ms < kRealStaleMs; }

double synthOut(const tmc::WallTime& wall, uint32_t now_ms) {
    const double h = wall.valid ? wall.minute / 60.0 : (now_ms - g_start_ms) / 3600000.0;
    return kSynthMeanC - kSynthAmpK * std::cos(2.0 * M_PI * (h - 3.0) / 24.0);   // coldest at 03:00
}

double outdoor(const tmc::WallTime& wall, uint32_t now_ms) {
    g_fallback = false;
    if (g_ambient == SimAmbient::Real) {
        if (realFresh(now_ms)) return g_real_c + g_offset_k;
        g_fallback = true;   // node silent: keep the test going on the synthetic night
    }
    return synthOut(wall, now_ms);
}
}  // namespace

namespace sim {

bool active() { return g_active; }

void start(SimAmbient ambient, double t0_c, uint32_t now_ms) {
    g_ambient = ambient;
    const double t0 = std::isfinite(t0_c) ? t0_c : (realFresh(now_ms) ? g_real_c : 20.0);
    g_out_c = ambient == SimAmbient::Real && realFresh(now_ms) ? g_real_c + g_offset_k : kSynthMeanC;
    g_plant.reset(t0 < 0.0 ? 0.0 : (t0 > 35.0 ? 35.0 : t0), g_out_c);
    g_active = true;
    g_start_ms = g_last_ms = now_ms;
    g_next_report_ms = now_ms;   // first model reading at once
}

void stop() { g_active = false; }

void setAmbient(SimAmbient ambient) { g_ambient = ambient; }

void setOffset(double k) {
    if (std::isfinite(k)) g_offset_k = k < -40.0 ? -40.0 : (k > 10.0 ? 10.0 : k);
}

void onRealRoom(uint32_t now_ms, double t_c, double rh) {
    g_real_ok = std::isfinite(t_c);
    g_real_c = t_c;
    g_real_rh = rh;
    g_real_ms = now_ms;
}

bool roomDue(uint32_t now_ms, double* t_c, double* rh) {
    if (!g_active || static_cast<int32_t>(now_ms - g_next_report_ms) < 0) return false;
    g_next_report_ms = now_ms + kReportMs;
    *t_c = std::round(g_plant.sensorC() * 100.0) / 100.0;
    *rh = realFresh(now_ms) ? g_real_rh : -1.0;
    return true;
}

void advance(uint32_t now_ms, bool relay_on, const tmc::WallTime& wall) {
    if (!g_active) return;
    double dt = (now_ms - g_last_ms) / 1000.0;
    g_last_ms = now_ms;
    if (dt > kMaxStepS) dt = kMaxStepS;
    g_out_c = outdoor(wall, now_ms);
    g_plant.step(dt, relay_on, g_out_c);
}

SimView view(uint32_t now_ms) {
    SimView v;
    v.active = g_active;
    v.ambient = g_ambient;
    v.fallback = g_fallback;
    v.offset_k = static_cast<float>(g_offset_k);
    v.real_ok = realFresh(now_ms);
    v.real_c = static_cast<float>(g_real_c);
    if (!g_active) return v;
    v.air_c = static_cast<float>(g_plant.airC());
    v.sensor_c = static_cast<float>(g_plant.sensorC());
    v.mass_c = static_cast<float>(g_plant.massC());
    v.return_c = static_cast<float>(g_plant.returnC());
    v.out_c = static_cast<float>(g_out_c);
    v.power_w = static_cast<float>(g_plant.powerW());
    v.valve_open = g_plant.valveOpen();
    v.elapsed_s = static_cast<uint32_t>(g_plant.elapsedS());
    v.open_s = static_cast<uint32_t>(g_plant.openS());
    v.heat_kwh = static_cast<float>(g_plant.heatKWh());
    return v;
}

}  // namespace sim
