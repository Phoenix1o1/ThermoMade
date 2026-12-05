// TermoMade control library — open-window detection (docs/04 §6.3).
// A room that cools by window_drop_c within window_detect_s (normal cooling with the heating off is
// ~10x slower) means a window or a door is open: the heating pauses for window_pause_min, so the
// valve does not pour billed hot water out of the window. The pause ends early on resume() (user),
// and the detector restarts empty afterwards (the room is still cold: that is not a new opening).
// Feed it fresh readings only (a held reading never moves). Pure C++, injected time.
#pragma once
#include <cstdint>
#include "tm_params.h"

namespace tmc {

class WindowDetector {
public:
    explicit WindowDetector(const ControlParams& p) : p_(&p) {}

    // t_c: fresh room temperature; ok = false when there is none (history cleared).
    // enabled = heating is wanted (no detection while OFF or in a forced phase).
    // Returns true while the pause is active.
    bool update(uint32_t now_ms, bool ok, double t_c, bool enabled);
    void resume();                       // user: "window closed" -> end the pause now
    bool paused() const { return paused_; }
    uint32_t leftS(uint32_t now_ms) const;
    double lastDropC() const { return drop_c_; }

private:
    void clearHistory() { n_ = 0; i_ = 0; have_sample_ = false; }

    const ControlParams* p_;
    static constexpr int kRing = 31;     // one sample per minute: up to 30 min of history
    double ring_[kRing] = {};
    int n_ = 0, i_ = 0;
    bool have_sample_ = false;
    uint32_t last_sample_ms_ = 0;
    bool paused_ = false;
    uint32_t pause_start_ms_ = 0;
    double drop_c_ = 0.0;
};

}  // namespace tmc
