#include "led.h"
#include <Arduino.h>
#include <math.h>
#include "base_config.h"
#include "light.h"

namespace {

enum class State : uint8_t { Off, Idle, Waiting, Heating, Window, Warning, Fault, Test };
const char* const kNames[] = {"off", "idle", "waiting", "heating", "window", "warning", "fault", "test"};

State g_state = State::Off;
uint8_t g_r = 255, g_g = 255, g_b = 255;   // last written (255 = force the first write)
uint32_t g_test_until_ms = 0;
uint8_t g_test_rgb[3] = {};
uint32_t g_last_write_ms = 0;

#ifdef TM_LED_WS2812_PIN
constexpr bool kWs2812 = true;
#else
constexpr bool kWs2812 = false;
#endif
// LEDC channels 0-2 (timers 0 and 1); the backlight uses channel 7 (timer 3, ui.cpp).
constexpr uint8_t kChan[3] = {0, 1, 2};
constexpr uint32_t kPwmHz = 5000;

// Smooth bump: 1 at the centre, 0 at +-w/2 (raised cosine).
float bump(float t_ms, float centre_ms, float w_ms) {
    const float x = (t_ms - centre_ms) / w_ms;
    if (x <= -0.5f || x >= 0.5f) return 0.0f;
    return 0.5f + 0.5f * cosf(2.0f * static_cast<float>(M_PI) * x);
}

// "lub-dub": a strong beat, then a weaker one; the rest of the period dark.
float heartbeat(uint32_t now, uint16_t period_ms, uint16_t pulse_ms, bool double_beat) {
    const float t = static_cast<float>(now % period_ms);
    float w = pulse_ms * 0.45f;
    if (w < 60.0f) w = 60.0f;
    float v = bump(t, w * 0.5f, w);
    if (double_beat) v += 0.6f * bump(t, pulse_ms * 0.55f + w * 0.5f, w);
    return v > 1.0f ? 1.0f : v;
}

float breath(uint32_t now, uint32_t period_ms, float floor_v) {
    const float ph = static_cast<float>(now % period_ms) / static_cast<float>(period_ms);
    const float v = 0.5f - 0.5f * cosf(2.0f * static_cast<float>(M_PI) * ph);
    return floor_v + (1.0f - floor_v) * v;
}

void write(uint8_t r, uint8_t g, uint8_t b, uint32_t now) {
    if (r == g_r && g == g_g && b == g_b) return;
#ifdef TM_LED_WS2812_PIN
    if (now - g_last_write_ms < 20u && (r | g | b)) return;   // ~50 Hz is plenty for a WS2812
    rgbLedWrite(TM_LED_WS2812_PIN, r, g, b);
#else
    ledcWrite(cfg::kPinLedR, r);
    ledcWrite(cfg::kPinLedG, g);
    ledcWrite(cfg::kPinLedB, b);
#endif
    g_last_write_ms = now;
    g_r = r, g_g = g, g_b = b;
}

State classify(const Snapshot& s) {
    const tmc::Status& st = s.st;
    if (s.seq == 0) return State::Warning;
    if (st.limp || (st.alarms & (tmc::kAlarmNoSensor | tmc::kAlarmContOn | tmc::kAlarmBudget))) return State::Fault;
    if (s.mode == tmc::Mode::Off) return State::Off;
    if (st.window_open) return State::Window;
    const bool node_bad = s.node_paired && (s.node.sensor_error || s.node_age_s == UINT32_MAX || s.node_age_s > 600u);
    if (st.held || node_bad || !s.sd_ok || (st.alarms & (tmc::kAlarmRoomLost | tmc::kAlarmDisagree | tmc::kAlarmTimeUnknown)))
        return State::Warning;
    if (st.valve_open) return State::Heating;
    const bool demand = st.heating_enabled && !st.waiting_sensors && st.next_action_s != UINT32_MAX;
    return demand ? State::Waiting : State::Idle;
}

}  // namespace

namespace led {

void begin() {
#ifdef TM_LED_WS2812_PIN
    for (int p : {cfg::kPinLedR, cfg::kPinLedG, cfg::kPinLedB}) {   // the on-board RGB stays off
        pinMode(p, OUTPUT);
        digitalWrite(p, HIGH);
    }
    rgbLedWrite(TM_LED_WS2812_PIN, 0, 0, 0);
#else
    const int pins[3] = {cfg::kPinLedR, cfg::kPinLedG, cfg::kPinLedB};
    for (int k = 0; k < 3; ++k) {
        digitalWrite(pins[k], HIGH);   // off before the PWM takes over (active LOW)
        pinMode(pins[k], OUTPUT);
        ledcAttachChannel(pins[k], kPwmHz, 8, kChan[k]);
        ledcOutputInvert(pins[k], true);   // duty = brightness
        ledcWrite(pins[k], 0);
    }
#endif
    g_r = g_g = g_b = 0;
    (void)kWs2812;
}

void loop(const Snapshot& s, uint32_t now) {
    const LedCfg& c = s.cfg.led;
    if (g_test_until_ms && static_cast<int32_t>(g_test_until_ms - now) > 0) {
        g_state = State::Test;
        write(g_test_rgb[0], g_test_rgb[1], g_test_rgb[2], now);
        return;
    }
    g_test_until_ms = 0;
    g_state = classify(s);
    if (s.seq != 0 && !c.enabled && g_state != State::Fault) {
        write(0, 0, 0, now);
        return;
    }
    // colour (0..1 per channel) and envelope
    float r = 0, g = 0, b = 0, v = 0;
    const uint16_t period = (s.seq != 0 && c.period_ms >= 400) ? c.period_ms : 1200;
    const uint16_t pulse = (s.seq != 0 && c.pulse_ms >= 100) ? c.pulse_ms : 400;
    switch (g_state) {
        case State::Fault: {   // double flash every 2 s, always visible (also with the LED disabled)
            const uint32_t t = now % 2000u;
            v = (t < 120u || (t >= 300u && t < 420u)) ? 1.0f : 0.0f;
            r = 1.0f;
            break;
        }
        case State::Warning:
            v = (now % 3000u) < 150u ? 1.0f : 0.0f;
            r = 1.0f, g = 0.45f;
            break;
        case State::Window:
            v = breath(now, 2000u, 0.1f);
            g = 0.8f, b = 1.0f;
            break;
        case State::Heating:
            v = heartbeat(now, period, pulse, true);
            r = 1.0f, g = 0.35f;
            break;
        case State::Waiting:
            v = 0.35f * heartbeat(now, period, pulse, false);
            r = 1.0f, g = 0.35f;
            break;
        case State::Idle:
            if (s.seq != 0 && !c.idle) break;
            v = 0.5f * breath(now, static_cast<uint32_t>(period) * 4u, 0.05f);
            b = 1.0f, g = 0.15f;
            break;
        default: break;
    }
    float peak = (s.seq != 0 ? c.bright : 60) / 255.0f;
    if (s.seq != 0 && c.night_dim && light::pct() >= 0 && light::pct() < 15) peak *= 0.25f;
    const float k = v * peak;
    auto chan = [&](float x) {   // gamma ~2 so the fade looks even
        const float y = x * k;
        int d = static_cast<int>(y * y * 255.0f + 0.5f);
        if (y > 0.0f && d == 0) d = 1;   // keep the dimmest step visible
        return static_cast<uint8_t>(d > 255 ? 255 : d);
    };
    write(chan(r), chan(g), chan(b), now);
}

const char* stateName() { return kNames[static_cast<int>(g_state)]; }

void test(uint8_t r, uint8_t g, uint8_t b, uint32_t ms) {
    g_test_rgb[0] = r, g_test_rgb[1] = g, g_test_rgb[2] = b;
    g_test_until_ms = millis() + (ms ? ms : 1);
}

}  // namespace led
