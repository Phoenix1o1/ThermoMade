// TermoMade room node — battery voltage (Heltec WiFi Kit 8 / D1 mini: A0; ESP32: TM_BAT_PIN).
//
// The divider between the battery and the ADC differs between boards and revisions, so the scale
// is calibrated once on the serial console with a multimeter reading of the battery:
//     bat              raw ADC, scale and computed voltage
//     bat cal 3987     "the battery measures 3987 mV now" -> scale stored in flash (kept by 'forget')
//     bat off          forget the calibration (no battery reported)
// A build flag can give a default scale: -D TM_BAT_SCALE=<mV per 1000 ADC counts>.
// Until calibrated nothing is reported. Readings outside 2.5..4.6 V mean "no battery" (USB only).
#pragma once
#include <cstdint>

namespace battery {
void begin();
// Measure (8 samples averaged). Call once per report (every 30 s): the ESP8266 ADC must not be
// read continuously while the radio is on.
void measure();
bool present();          // calibrated and a plausible voltage
uint16_t mv();           // 0 if not present
int8_t pct();            // 0..100 (Li-ion curve), -1 if not present
bool low();              // below 3.45 V
void console(const char* args);   // 'bat' command
}  // namespace battery
