// TermoMade base — persistent settings in NVS.
//  * "cfg" blob: parameters, schedule, mode, touch calibration, display, radio (CRC + version)
//  * "ps"  blob: learned state (I per band, CYD sensor offset, today's counters)
//  * "prof" blob: learned day profile (duty per half hour, LIMP)
// A blob with a wrong magic/version/size/CRC is ignored -> defaults (never half-applied).
#pragma once
#include <cstdint>
#include "tm_controller.h"
#include "tm_return.h"
#include "tm_sync.h"

struct TouchCal {
    int16_t x_min = 300, x_max = 3800;   // raw X at screen left / right
    int16_t y_min = 300, y_max = 3800;   // raw Y at screen top / bottom
    uint8_t swap_xy = 1;                 // landscape on the CYD: raw Y -> screen X
    uint8_t invert_x = 0;
    uint8_t invert_y = 0;
};

// Status LED (RGB on the back of the CYD, or a WS2812 with -D TM_LED_WS2812_PIN=n):
// red = fault, heartbeat (warm white/orange "lub-dub") = heating, slow blue breath = idle.
struct LedCfg {
    uint8_t enabled = 1;
    uint8_t bright = 60;          // 1..255 peak brightness
    uint16_t period_ms = 1200;    // heartbeat period (one beat every ...)
    uint16_t pulse_ms = 400;      // length of the double beat inside the period
    uint8_t idle = 1;             // 1 = slow blue breath when idle, 0 = dark when all is fine
    uint8_t night_dim = 1;        // 1 = 1/4 brightness while the room is dark (LDR)
};

struct Settings {
    tmc::ControlParams params;
    tmc::WeekSchedule schedule = tmc::WeekSchedule::makeDefault();
    tmc::Mode mode = tmc::Mode::Auto;
    TouchCal touch;
    uint8_t screen_timeout_s = 30;
    uint8_t brightness = 180;            // 10..255: maximum backlight when the screen is on
    uint8_t brightness_min = 12;         // auto-brightness: level in a dark room
    uint8_t auto_brightness = 1;         // 1 = scale between min and max with the room light (LDR)
    uint8_t net_id = 0;                  // ESP-NOW network id, generated at first boot
    uint8_t ap_channel = 1;
    LedCfg led;
    // power / enclosure heat: CPU at 80 MHz while the screen is off (240 while on), Wi-Fi AP power
    uint8_t eco_cpu = 1;
    uint8_t wifi_tx_qdbm = 44;           // quarter-dBm (8..78): 44 = 11 dBm, plenty for one flat
};

namespace settings {
// Load (defaults if missing/corrupt). Generates a net_id on first boot.
Settings load();
bool save(const Settings& s);
bool loadPersistent(tmc::PersistentState* ps);
bool savePersistent(const tmc::PersistentState& ps);
// Learned day profile (tmc::DayProfile::Data), saved with the learned state.
bool loadProfile(tmc::DayProfile::Data* d);
bool saveProfile(const tmc::DayProfile::Data& d);
// Boot number, +1 at every start (identifies log lines; a factory reset keeps it).
uint32_t nextBoot();
// Planned return.
bool loadReturn(tmc::ReturnPlan* p);
bool saveReturn(const tmc::ReturnPlan& p);
// Remote access (NVS "tmnet"): Wi-Fi networks, VPS, and what was last requested from outside.
tmy::NetCfg loadNet();
bool saveNet(const tmy::NetCfg& c);
bool loadGate(tmy::GateState* g);
bool saveGate(const tmy::GateState& g);
void factoryReset();
}  // namespace settings
