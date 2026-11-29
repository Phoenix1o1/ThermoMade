#include "display.h"
#if defined(TM_NODE_OLED)
#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>
#include <cstdio>
#include <cstring>
#include "node_config.h"

namespace {
// Hardware I2C on the bus already started in setup() (SDA 4, SCL 5); reset on GPIO 16.
U8G2_SSD1306_128X32_UNIVISION_F_HW_I2C g_oled(U8G2_R0, cfg::kPinOledReset);
bool g_ok = false;
NodeView g_last;
bool g_have_last = false;
uint32_t g_drawn_ms = 0;
bool g_blink = false;

bool same(const NodeView& a, const NodeView& b) {
    return a.sensor_ok == b.sensor_ok && a.link == b.link && a.channel == b.channel && a.identify == b.identify &&
           static_cast<int>(a.t_c * 10) == static_cast<int>(b.t_c * 10) && static_cast<int>(a.rh) == static_cast<int>(b.rh);
}
}  // namespace

namespace display {

void begin() {
    g_oled.setBusClock(cfg::kI2cHz);   // same speed as the sensors
    g_ok = g_oled.begin();
    g_oled.setContrast(40);            // low: less burn-in, less heat near the sensor
    g_oled.clearBuffer();
    g_oled.setFont(u8g2_font_helvB10_tr);
    g_oled.drawStr(0, 20, "TermoMade");
    g_oled.sendBuffer();
    Serial.printf("[oled] %s\n", g_ok ? "SSD1306 128x32 ready" : "NOT found");
}

void show(const NodeView& v, uint32_t now_ms) {
    if (!g_ok) return;
    const bool minute = now_ms - g_drawn_ms >= 60000u;
    const bool blink = v.identify && (now_ms / 250) % 2;
    if (g_have_last && same(v, g_last) && !minute && blink == g_blink) return;
    g_blink = blink;
    g_last = v;
    g_have_last = true;
    g_drawn_ms = now_ms;
    const int dx = static_cast<int>((now_ms / 60000u) % 4u);   // slow drift against burn-in

    g_oled.clearBuffer();
    if (blink) {
        g_oled.drawBox(0, 0, 128, 32);
        g_oled.sendBuffer();
        return;
    }
    char buf[24];
    // line 1: temperature (big) and humidity
    g_oled.setFont(u8g2_font_helvB14_tf);
    if (v.sensor_ok) snprintf(buf, sizeof buf, "%.1f\xb0" "C", v.t_c);
    else snprintf(buf, sizeof buf, "--.-\xb0" "C");
    g_oled.drawStr(dx, 16, buf);
    if (v.sensor_ok && v.rh >= 0.0) {
        g_oled.setFont(u8g2_font_helvB10_tr);
        snprintf(buf, sizeof buf, "%.0f%%", v.rh);
        g_oled.drawStr(124 - g_oled.getStrWidth(buf) - (3 - dx), 15, buf);
    }
    // line 2: link to the base
    g_oled.setFont(u8g2_font_6x10_tr);
    if (!v.sensor_ok) snprintf(buf, sizeof buf, "ERRORE SENSORE");
    else if (v.link == Link::Ok) snprintf(buf, sizeof buf, "base ok  (canale %u)", v.channel);
    else if (v.link == Link::NoAnswer) snprintf(buf, sizeof buf, "base non risponde");
    else snprintf(buf, sizeof buf, "non accoppiato");
    g_oled.drawStr(dx, 31, buf);
    g_oled.sendBuffer();
}

}  // namespace display
#endif
