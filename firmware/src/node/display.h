// TermoMade room node — optional 128x32 OLED (Heltec WiFi Kit 8, SSD1306 on the shared I2C bus).
// Built only with -D TM_NODE_OLED=1; otherwise every call is an empty inline.
// Italian text (parents). Low contrast and a 0..3 px drift every minute against burn-in.
// With a working link it alternates every 5 s: page 1 = this sensor (temperature, humidity, link),
// page 2 = the thermostat (house temperature, setpoint, valve, mode) from the base's last ACK.
#pragma once
#include <cstdint>

enum class Link : uint8_t { Unpaired, Ok, NoAnswer };

struct NodeView {
    bool sensor_ok = false;
    double t_c = 0.0;
    double rh = -1.0;
    Link link = Link::Unpaired;
    uint8_t channel = 0;
    bool identify = false;   // base asked "which one is it?": blink
    int8_t bat_pct = -1;     // battery charge, -1 = no battery / not calibrated
    bool updating = false;   // firmware update starting
    // What the base reported in its last ACK (valid only when `base` is true and the link is ok)
    bool base = false;
    bool base_t_ok = false;
    double base_t_c = 0.0;   // temperature the thermostat regulates on (fused)
    double base_sp_c = 0.0;  // current setpoint
    uint8_t valve = 0;       // 0 closed, 1 open, 2 closed and waiting (lockout)
    uint8_t mode = 0;        // tmc::Mode: 0 AUTO, 1 GIORNO, 2 NOTTE, 3 VIA, 4 SPENTO
    uint8_t alarms = 0;      // low byte of the controller alarm bits
};

namespace display {
#if defined(TM_NODE_OLED)
void begin();
void show(const NodeView& v, uint32_t now_ms);   // redraws only on a change, a page flip or once a minute
#else
inline void begin() {}
inline void show(const NodeView&, uint32_t) {}
#endif
}  // namespace display
