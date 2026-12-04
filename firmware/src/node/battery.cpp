#include "battery.h"
#include <Arduino.h>
#include "node_config.h"
#include "radio.h"

namespace {
uint32_t g_scale = 0;    // mV per 1000 ADC counts, 0 = not calibrated
uint32_t g_raw = 0;      // last averaged raw reading (x1, 0..1023 ESP8266 / 0..4095 ESP32)
uint16_t g_mv = 0;
bool g_present = false;

#if defined(ESP8266)
constexpr bool kHasAdc = true;
uint32_t readRaw() { return static_cast<uint32_t>(analogRead(A0)); }
#elif defined(TM_BAT_PIN)
constexpr bool kHasAdc = true;
uint32_t readRaw() { return static_cast<uint32_t>(analogRead(TM_BAT_PIN)); }
#else
constexpr bool kHasAdc = false;
uint32_t readRaw() { return 0; }
#endif

// Li-ion open-circuit curve (approximate; a loaded cell reads a little lower).
int8_t curve(uint16_t mv) {
    static const uint16_t v[] = {3300, 3500, 3600, 3700, 3750, 3800, 3900, 4000, 4100, 4200};
    static const uint8_t p[] = {0, 5, 12, 25, 35, 45, 60, 75, 88, 100};
    if (mv <= v[0]) return 0;
    for (int i = 1; i < 10; ++i)
        if (mv <= v[i]) return static_cast<int8_t>(p[i - 1] + (p[i] - p[i - 1]) * (mv - v[i - 1]) / (v[i] - v[i - 1]));
    return 100;
}
}  // namespace

namespace battery {

void begin() {
    g_scale = storeLoadBatScale();
#ifdef TM_BAT_SCALE
    if (g_scale == 0) g_scale = TM_BAT_SCALE;
#endif
    if (!kHasAdc) g_scale = 0;
    measure();
    if (g_scale) Serial.printf("[bat] scale %lu mV/1000 counts: %s %u mV\n", static_cast<unsigned long>(g_scale),
                               g_present ? "battery" : "no battery,", g_mv);
}

void measure() {
    if (!kHasAdc) return;
    uint32_t sum = 0;
    for (int i = 0; i < 8; ++i) {
        sum += readRaw();
        delay(2);
    }
    g_raw = sum / 8u;
    const uint32_t mv = g_raw * g_scale / 1000u;
    g_present = g_scale != 0 && mv >= 2500u && mv <= 4600u;
    g_mv = g_present ? static_cast<uint16_t>(mv) : 0;
}

bool present() { return g_present; }
uint16_t mv() { return g_mv; }
int8_t pct() { return g_present ? curve(g_mv) : -1; }
bool low() { return g_present && g_mv < 3450u; }

void console(const char* args) {
    if (!kHasAdc) {
        Serial.println("no battery ADC on this board (ESP32: build with -D TM_BAT_PIN=<gpio>)");
        return;
    }
    measure();
    if (args && !strncmp(args, "cal ", 4)) {
        const long mv = strtol(args + 4, nullptr, 10);
        if (mv < 2500 || mv > 4600 || g_raw < 10) {
            Serial.println("ERR usage: bat cal <battery mV, 2500..4600, measured now with a multimeter>");
            return;
        }
        g_scale = static_cast<uint32_t>(mv) * 1000u / g_raw;
        storeSaveBatScale(g_scale);
        measure();
        Serial.printf("OK scale %lu stored: %u mV (%d %%)\n", static_cast<unsigned long>(g_scale), g_mv, pct());
        return;
    }
    if (args && !strcmp(args, "off")) {
        g_scale = 0;
        storeSaveBatScale(0);
        measure();
        Serial.println("OK battery report off");
        return;
    }
    Serial.printf("bat raw %lu  scale %lu  -> %s %u mV %d %%%s\n", static_cast<unsigned long>(g_raw),
                  static_cast<unsigned long>(g_scale), g_present ? "battery" : "none", g_mv, pct(),
                  g_scale ? "" : "  (not calibrated: 'bat cal <mV>')");
}

}  // namespace battery
