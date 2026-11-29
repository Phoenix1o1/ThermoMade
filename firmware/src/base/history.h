// TermoMade base — temperature / setpoint / valve history for the graphs (screen and web page).
// RAM ring buffer: one bucket every 2 min, 48 h (1440 buckets, ~8.6 kB). Lost on reboot (the SD
// card keeps the full per-minute log). Written by the control task, read by the UI and the web
// server: a mutex guards it.
#pragma once
#include <cstdint>

namespace history {

constexpr uint32_t kBucketS = 120;
constexpr int kBuckets = 48 * 3600 / kBucketS;

struct Point {
    float t_c = 0.0f;       // mean control temperature over the point
    float sp_c = 0.0f;      // setpoint at the end of the point
    uint8_t valve_pct = 0;  // share of the time the valve was open, 0..100
    bool has_t = false;     // no valid temperature in this interval
    bool has_sp = false;    // heating off (no setpoint) or nothing recorded yet
};

// Control task, every control period. t_valid = false: no temperature now. sp_valid = false: heating off.
void tick(uint32_t now_ms, bool t_valid, double t_c, bool sp_valid, double sp_c, bool valve_open);

// Last `window_s` seconds, oldest first, at most `max_pts` points (buckets merged evenly).
// Returns the number of points written; *step_s = seconds per point. Points before the first
// recorded bucket come back empty (has_t = has_sp = false), so the time axis is always full.
int read(uint32_t window_s, Point* out, int max_pts, uint32_t* step_s);

}  // namespace history
