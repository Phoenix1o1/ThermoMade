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
int g_page = 0;

constexpr uint32_t kPageMs = 5000;   // sensor page / thermostat page

int tenths(double v) { return static_cast<int>(v * 10.0 + (v < 0 ? -0.5 : 0.5)); }

bool same(const NodeView& a, const NodeView& b) {
    return a.sensor_ok == b.sensor_ok && a.link == b.link && a.channel == b.channel && a.identify == b.identify &&
           tenths(a.t_c) == tenths(b.t_c) && static_cast<int>(a.rh) == static_cast<int>(b.rh) && a.base == b.base &&
           a.base_t_ok == b.base_t_ok && tenths(a.base_t_c) == tenths(b.base_t_c) &&
           tenths(a.base_sp_c) == tenths(b.base_sp_c) && a.valve == b.valve && a.mode == b.mode &&
           a.bat_pct / 5 == b.bat_pct / 5 && a.updating == b.updating;
}

const char* modeWord(uint8_t m) {   // same words as the thermostat screen
    switch (m) {
        case 0: return "AUTO";
        case 1: return "GIORNO";
        case 2: return "NOTTE";
        case 3: return "VIA";
        case 4: return "SPENTO";
        default: return "";
    }
}

int rightX(const char* s, int dx) { return 127 - (3 - dx) - g_oled.getStrWidth(s); }

// Page 1: this sensor.
void drawSensor(const NodeView& v, int dx) {
    char buf[24];
    g_oled.setFont(u8g2_font_helvB14_tf);
    if (v.sensor_ok) snprintf(buf, sizeof buf, "%.1f\xb0" "C", v.t_c);
    else snprintf(buf, sizeof buf, "--.-\xb0" "C");
    g_oled.drawStr(dx, 16, buf);
    if (v.sensor_ok && v.rh >= 0.0) {
        g_oled.setFont(u8g2_font_helvB10_tr);
        snprintf(buf, sizeof buf, "%.0f%%", v.rh);
        g_oled.drawStr(rightX(buf, dx), 15, buf);
    }
    g_oled.setFont(u8g2_font_6x10_tr);
    if (!v.sensor_ok) snprintf(buf, sizeof buf, "ERRORE SENSORE");
    else if (v.link == Link::Ok && v.bat_pct >= 0) snprintf(buf, sizeof buf, "base ok  batt. %d%%", v.bat_pct);
    else if (v.link == Link::Ok) snprintf(buf, sizeof buf, "base ok  (canale %u)", v.channel);
    else if (v.link == Link::NoAnswer) snprintf(buf, sizeof buf, "base non risponde");
    else snprintf(buf, sizeof buf, "non accoppiato");
    g_oled.drawStr(dx, 31, buf);
}

// Page 2: the thermostat, from the base's last ACK.
//   19.8°C          imposta        <- house temperature the thermostat regulates on | setpoint
//                    20.0°
//   valvola APERTA       AUTO      <- valve | mode
void drawBase(const NodeView& v, int dx) {
    char buf[24];
    g_oled.setFont(u8g2_font_helvB14_tf);
    if (v.base_t_ok) snprintf(buf, sizeof buf, "%.1f\xb0" "C", v.base_t_c);
    else snprintf(buf, sizeof buf, "--.-\xb0" "C");
    g_oled.drawStr(dx, 16, buf);
    if (v.mode == 4) {   // SPENTO: no setpoint
        g_oled.setFont(u8g2_font_helvB10_tr);
        g_oled.drawStr(rightX("SPENTO", dx), 15, "SPENTO");
    } else {
        g_oled.setFont(u8g2_font_5x7_tr);
        g_oled.drawStr(rightX("imposta", dx), 7, "imposta");
        g_oled.setFont(u8g2_font_helvB10_tf);
        snprintf(buf, sizeof buf, "%.1f\xb0", v.base_sp_c);
        g_oled.drawStr(rightX(buf, dx), 19, buf);
    }
    g_oled.setFont(u8g2_font_6x10_tr);
    g_oled.drawStr(dx, 31, v.valve == 1 ? "valvola APERTA" : "valvola chiusa");
    if (v.mode != 4) g_oled.drawStr(rightX(modeWord(v.mode), dx), 31, modeWord(v.mode));
}
}  // namespace

namespace display {

void begin() {
    g_oled.setBusClock(cfg::kI2cHz);   // same speed as the sensors
    pinMode(cfg::kPinOledReset, OUTPUT);   // the SSD1306 ignores I2C while held in reset
    digitalWrite(cfg::kPinOledReset, LOW);
    delay(5);
    digitalWrite(cfg::kPinOledReset, HIGH);
    delay(5);
    Wire.beginTransmission(0x3C);      // U8g2's begin() returns true even with no display
    g_ok = Wire.endTransmission() == 0 && g_oled.begin();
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
    const int page = v.base && v.sensor_ok ? static_cast<int>((now_ms / kPageMs) % 2) : 0;
    if (g_have_last && same(v, g_last) && !minute && blink == g_blink && page == g_page) return;
    g_blink = blink;
    g_page = page;
    g_last = v;
    g_have_last = true;
    g_drawn_ms = now_ms;
    const int dx = static_cast<int>((now_ms / 60000u) % 4u);   // slow drift against burn-in

    g_oled.clearBuffer();
    if (v.updating) {
        g_oled.setFont(u8g2_font_6x10_tr);
        g_oled.drawStr(dx, 14, "AGGIORNAMENTO...");
        g_oled.drawStr(dx, 28, "non spegnere");
    } else if (blink) g_oled.drawBox(0, 0, 128, 32);
    else if (page == 1) drawBase(v, dx);
    else drawSensor(v, dx);
    g_oled.sendBuffer();
}

}  // namespace display
#endif
