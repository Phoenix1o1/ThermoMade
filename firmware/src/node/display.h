// TermoMade room node — optional 128x32 OLED (Heltec WiFi Kit 8, SSD1306 on the shared I2C bus).
// Built only with -D TM_NODE_OLED=1; otherwise every call is an empty inline.
// Italian text (parents). Low contrast and a 0..3 px drift every minute against burn-in.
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
};

namespace display {
#if defined(TM_NODE_OLED)
void begin();
void show(const NodeView& v, uint32_t now_ms);   // redraws only when something changed or once a minute
#else
inline void begin() {}
inline void show(const NodeView&, uint32_t) {}
#endif
}  // namespace display
