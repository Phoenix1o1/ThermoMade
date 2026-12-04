// TermoMade base — status LED.
//
// Hardware: the CYD's RGB LED (GPIO 4 red, 16 green, 17 blue, active LOW, on the back of the
// board: visible through the enclosure's back gap / as a glow on the wall), driven by LEDC PWM.
// With -D TM_LED_WS2812_PIN=<gpio> a WS2812 (NeoPixel) on that pin is driven instead (one pixel,
// e.g. glued behind a light pipe); the RGB pins then stay off.
//
// What it shows (highest first):
//   fault     red, double flash every 2 s     no usable temperature (LIMP / FAIL), valve open
//                                             too long, budget exceeded, SD or room-node errors
//                                             are "warning" below, not fault
//   warning   amber, one short blink / 3 s    room node silent or sensor error, held reading,
//                                             SD card missing, clock unknown
//   window    cyan breath (2 s)               open window detected: heating paused
//   heating   heartbeat ("lub-dub")           valve open: orange; heat wanted, waiting: dim
//             every period_ms                 orange single beat
//   idle      slow blue breath (period x 4)   all fine, no heat needed (LedCfg::idle = 0: dark)
//   off       dark                            mode OFF (and LedCfg::enabled = 0)
// Brightness LedCfg::bright; with night_dim the LED runs at 1/4 while the room is dark (LDR).
// Runs in the UI task (loop()), ~60 Hz; no effect on the control task.
#pragma once
#include <cstdint>
#include "shared.h"

namespace led {
void begin();
void loop(const Snapshot& s, uint32_t now_ms);   // UI task, every pass
const char* stateName();                          // "fault", "warning", ... (console / web)
void test(uint8_t r, uint8_t g, uint8_t b, uint32_t ms);   // console 'led test': fixed colour for ms
}  // namespace led
