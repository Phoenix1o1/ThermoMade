#include "tm_fusion.h"

namespace tmc {

double Median3::push(double v) {
    b_[i_] = v;
    i_ = (i_ + 1) % 3;
    if (n_ < 3) ++n_;
    if (n_ == 1) return v;
    if (n_ == 2) return (b_[0] + b_[1] + b_[2] - b_[i_]) / 2.0;  // mean of the two stored values
    const double a = b_[0], b = b_[1], c = b_[2];
    if ((a <= b && b <= c) || (c <= b && b <= a)) return b;
    if ((b <= a && a <= c) || (c <= a && a <= b)) return a;
    return c;
}

bool Fusion::plausible(double t) const {
    return t == t && t >= p_->t_valid_min_c && t <= p_->t_valid_max_c;
}

void Fusion::restoreOffset(double offset, double learned_s) {
    if (offset == offset && offset > -10.0 && offset < 10.0 && learned_s >= 0.0) {
        offset_ = offset;
        learned_s_ = learned_s;
    }
}

void Fusion::onRoom(uint32_t now_ms, double t_c, double rh) {
    if (!plausible(t_c)) return;            // ignored: the node goes stale if this persists
    room_t_ = p_->median3 ? room_med_.push(t_c) : t_c;
    room_rx_ms_ = now_ms;
    have_room_ = true;
    room_rh_ = (rh == rh && rh >= 0.0 && rh <= 100.0) ? rh : -1.0;

    // slope estimate, updated at most every 5 minutes
    if (!slope_init_) {
        slope_init_ = true;
        slope_prev_t_ = room_t_;
        slope_prev_ms_ = now_ms;
    } else {
        const uint32_t dms = now_ms - slope_prev_ms_;
        if (dms >= 300000u) {
            const double dh = static_cast<double>(dms) / 3.6e6;
            const double inst = (room_t_ - slope_prev_t_) / dh;
            slope_c_h_ += 0.5 * (inst - slope_c_h_);
            slope_prev_t_ = room_t_;
            slope_prev_ms_ = now_ms;
        }
    }
}

void Fusion::onBase(uint32_t now_ms, bool ok, double t_c) {
    if (ok && plausible(t_c)) {
        base_t_ = p_->median3 ? base_med_.push(t_c) : t_c;
        base_rx_ms_ = now_ms;
        have_base_ = true;
        base_fail_count_ = 0;
    } else if (++base_fail_count_ >= 3) {
        have_base_ = false;
        base_med_.reset();
    }
}

const FusionOut& Fusion::update(uint32_t now_ms, bool base_disturbed) {
    const ControlParams& p = *p_;
    const uint32_t stale_ms = p.stale_s * 1000u;
    // validity time: a silent sensor's last value keeps controlling until hold_ms
    const uint32_t hold_ms = (p.hold_s > p.stale_s ? p.hold_s : p.stale_s) * 1000u;
    double dt = 0.0;
    if (have_last_update_) dt = static_cast<double>(now_ms - last_update_ms_) / 1000.0;
    have_last_update_ = true;
    last_update_ms_ = now_ms;

    // Latch loss: after 49.7 days the unsigned age would wrap and a dead sensor would look
    // fresh again. A sensor past its validity time must deliver a new sample to come back, and
    // its median filter restarts (no old value mixed into the first new readings).
    if (have_room_ && now_ms - room_rx_ms_ > hold_ms) {
        have_room_ = false;
        room_med_.reset();
        slope_init_ = false;
    }
    if (have_base_ && now_ms - base_rx_ms_ > hold_ms) {
        have_base_ = false;
        base_med_.reset();
    }
    out_.room_age_ms = have_room_ ? now_ms - room_rx_ms_ : UINT32_MAX;
    out_.base_age_ms = have_base_ ? now_ms - base_rx_ms_ : UINT32_MAX;
    out_.room_ok = have_room_;
    out_.base_ok = have_base_;
    out_.room_fresh = have_room_ && out_.room_age_ms <= stale_ms;
    out_.base_fresh = have_base_ && out_.base_age_ms <= stale_ms;
    out_.t_room = room_t_;
    out_.rh_room = out_.room_fresh ? room_rh_ : -1.0;
    out_.t_base_raw = base_t_;

    // offset learning (base - room), only while the room is steady and the CYD is not heating.
    // Not while the two disagree once the offset is known: a room sensor stuck at a warm value
    // (slope 0, so "steady") would otherwise drag the offset after it in a few hours and the
    // "trust the colder one" protection below would silently stop working.
    const double abs_slope = slope_c_h_ < 0 ? -slope_c_h_ : slope_c_h_;
    const bool known = learned_s_ >= p.offset_min_learn_s;
    double gap = room_t_ - (base_t_ - offset_);
    if (gap < 0) gap = -gap;
    const bool agree = !known || gap <= p.disagree_c;
    if (out_.room_fresh && out_.base_fresh && !base_disturbed && agree && abs_slope <= p.offset_learn_max_slope_c_h &&
        dt > 0.0 && dt < 600.0) {
        const double diff = base_t_ - room_t_;
        if (learned_s_ <= 0.0) offset_ = diff;   // first eligible sample: start from the measured gap
        else offset_ += dt / (p.tau_offset_s + dt) * (diff - offset_);
        learned_s_ += dt;
    }
    out_.offset = offset_;
    out_.offset_learned_s = learned_s_;
    out_.offset_ready = learned_s_ >= p.offset_min_learn_s;
    out_.t_base_corr = base_t_ - offset_;

    // disagreement (only meaningful once the offset is known, and between fresh readings)
    if (out_.room_fresh && out_.base_fresh && out_.offset_ready) {
        double d = out_.t_room - out_.t_base_corr;
        if (d < 0) d = -d;
        if (d > p.disagree_c) disagree_acc_s_ += dt;
        else disagree_acc_s_ = 0.0;
    } else {
        disagree_acc_s_ = 0.0;
    }
    out_.disagree = disagree_acc_s_ >= static_cast<double>(p.disagree_s);

    // Fresh sensors first; a held (silent but still valid) reading only when no fresh one exists.
    out_.held = false;
    const bool rf = out_.room_fresh, bf = out_.base_fresh && out_.offset_ready;
    if (rf && bf && !out_.disagree) {
        out_.src = TempSource::Fused;
        out_.t_c = p.w_room * out_.t_room + (1.0 - p.w_room) * out_.t_base_corr;
    } else if (rf && bf) {
        // Disagreement: one of the two is wrong and we cannot know which. Trust the COLDER one:
        // a sensor frozen at a warm value must never hide a freezing house (worst case: some
        // extra heating until the alarm is looked at).
        const bool room_colder = out_.t_room <= out_.t_base_corr;
        out_.src = room_colder ? TempSource::RoomOnly : TempSource::BaseOnly;
        out_.t_c = room_colder ? out_.t_room : out_.t_base_corr;
    } else if (rf) {
        out_.src = TempSource::RoomOnly;
        out_.t_c = out_.t_room;
    } else if (out_.base_fresh && (out_.offset_ready || (!out_.room_ok && learned_s_ > 0.0))) {
        // the CYD alone, corrected by its learned offset (partly learned only if the room node is
        // gone for good; never with no offset at all: it reads 2-3 K warm -> LIMP is safer)
        out_.src = TempSource::BaseOnly;
        out_.t_c = out_.t_base_corr;
    } else if (out_.room_ok) {
        out_.src = TempSource::RoomOnly;   // held room reading (validity time)
        out_.t_c = out_.t_room;
        out_.held = true;
    } else if (out_.base_ok && learned_s_ > 0.0) {
        out_.src = TempSource::BaseOnly;
        out_.t_c = out_.t_base_corr;
        out_.held = true;
    } else {
        out_.src = TempSource::None;
    }
    return out_;
}

}  // namespace tmc
