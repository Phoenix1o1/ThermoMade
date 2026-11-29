#include "history.h"
#include <climits>
#include <mutex>

namespace history {
namespace {

struct Bucket {
    int16_t t_c100;    // INT16_MIN = none
    int16_t sp_c100;   // INT16_MIN = none
    uint8_t valve_pct;
};

Bucket g_ring[kBuckets];
int g_head = 0;          // next slot to write
int g_count = 0;         // buckets stored
std::mutex g_mx;

// bucket being filled (control task only)
bool g_started = false;
uint32_t g_start_ms = 0;
double g_t_sum = 0.0;
uint32_t g_t_n = 0, g_ticks = 0, g_open = 0;
bool g_sp_ok = false;
double g_sp = 0.0;

int16_t c100(double c) {
    const double v = c * 100.0 + (c >= 0 ? 0.5 : -0.5);
    return static_cast<int16_t>(v < -32000 ? -32000 : (v > 32000 ? 32000 : v));
}

void push() {
    Bucket b;
    b.t_c100 = g_t_n ? c100(g_t_sum / g_t_n) : INT16_MIN;
    b.sp_c100 = g_sp_ok ? c100(g_sp) : INT16_MIN;
    b.valve_pct = static_cast<uint8_t>(g_ticks ? (g_open * 100u + g_ticks / 2) / g_ticks : 0);
    std::lock_guard<std::mutex> lk(g_mx);
    g_ring[g_head] = b;
    g_head = (g_head + 1) % kBuckets;
    if (g_count < kBuckets) ++g_count;
}

}  // namespace

void tick(uint32_t now_ms, bool t_valid, double t_c, bool sp_valid, double sp_c, bool valve_open) {
    if (!g_started) {
        g_started = true;
        g_start_ms = now_ms;
    }
    if (t_valid) {
        g_t_sum += t_c;
        ++g_t_n;
    }
    ++g_ticks;
    if (valve_open) ++g_open;
    g_sp_ok = sp_valid;
    g_sp = sp_c;
    if (now_ms - g_start_ms >= kBucketS * 1000u) {
        push();
        g_start_ms += kBucketS * 1000u;
        if (now_ms - g_start_ms >= kBucketS * 1000u) g_start_ms = now_ms;   // long stall: resync
        g_t_sum = 0.0;
        g_t_n = g_ticks = g_open = 0;
    }
}

int read(uint32_t window_s, Point* out, int max_pts, uint32_t* step_s) {
    if (max_pts <= 0) return 0;
    int want = static_cast<int>(window_s / kBucketS);
    if (want < 1) want = 1;
    if (want > kBuckets) want = kBuckets;
    const int group = (want + max_pts - 1) / max_pts;   // buckets per point
    const int npts = want / group;
    want = npts * group;
    if (step_s) *step_s = group * kBucketS;
    std::lock_guard<std::mutex> lk(g_mx);
    for (int p = 0; p < npts; ++p) {
        double ts = 0.0, vs = 0.0;
        int tn = 0, vn = 0;
        Point pt;
        for (int k = 0; k < group; ++k) {
            const int age = want - (p * group + k);   // 1 = newest bucket
            if (age > g_count) continue;
            const Bucket& b = g_ring[(g_head - age + kBuckets) % kBuckets];
            ++vn;
            vs += b.valve_pct;
            if (b.t_c100 != INT16_MIN) {
                ts += b.t_c100 / 100.0;
                ++tn;
            }
            if (b.sp_c100 != INT16_MIN) {
                pt.sp_c = b.sp_c100 / 100.0f;
                pt.has_sp = true;
            } else {
                pt.has_sp = false;   // the last bucket of the group decides
            }
        }
        if (tn) {
            pt.has_t = true;
            pt.t_c = static_cast<float>(ts / tn);
        }
        if (vn) pt.valve_pct = static_cast<uint8_t>(vs / vn + 0.5);
        out[p] = pt;
    }
    return npts;
}

}  // namespace history
