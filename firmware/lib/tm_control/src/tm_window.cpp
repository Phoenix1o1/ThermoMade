#include "tm_window.h"

namespace tmc {

bool WindowDetector::update(uint32_t now_ms, bool ok, double t_c, bool enabled) {
    const ControlParams& p = *p_;
    if (paused_) {
        const uint32_t len_ms = static_cast<uint32_t>(p.window_pause_min) * 60000u;
        if (!p.window_detect || !enabled || now_ms - pause_start_ms_ >= len_ms) resume();
        return paused_;
    }
    if (!p.window_detect || !enabled || !ok || !(t_c == t_c)) {
        clearHistory();
        return false;
    }
    if (!have_sample_ || now_ms - last_sample_ms_ >= 60000u) {
        have_sample_ = true;
        last_sample_ms_ = now_ms;
        ring_[i_] = t_c;
        i_ = (i_ + 1) % kRing;
        if (n_ < kRing) ++n_;
    }
    // warmest reading within the detection window (1 sample per minute)
    int span = static_cast<int>(p.window_detect_s / 60u);
    if (span < 2) span = 2;
    if (span > n_) span = n_;
    double hi = t_c;
    for (int k = 1; k <= span; ++k) {
        const double v = ring_[(i_ - k + kRing) % kRing];
        if (v > hi) hi = v;
    }
    if (n_ >= 3 && hi - t_c >= p.window_drop_c) {
        paused_ = true;
        pause_start_ms_ = now_ms;
        drop_c_ = hi - t_c;
    }
    return paused_;
}

void WindowDetector::resume() {
    paused_ = false;
    clearHistory();
}

uint32_t WindowDetector::leftS(uint32_t now_ms) const {
    if (!paused_) return 0;
    const uint32_t len_ms = static_cast<uint32_t>(p_->window_pause_min) * 60000u;
    const uint32_t gone = now_ms - pause_start_ms_;
    return gone >= len_ms ? 0 : (len_ms - gone + 999u) / 1000u;
}

}  // namespace tmc
