// TermoMade base — data shared between tasks.
//   control task (core 1, prio 3): owns the Controller, the Settings and the relay; publishes Snapshot
//   radio task   (core 0, prio 4): ESP-NOW frames -> samples; answers with ACKs from the Snapshot
//   logger task  (core 0, prio 1): SD card
//   loop()       (core 1, prio 1): display + touch + serial CLI -> Requests
// Nothing outside the control task changes the controller or the settings directly: everything
// goes through the request queue (small changes) or the schedule mailbox (a whole week).
#pragma once
#include <Arduino.h>
#include "radio_base.h"
#include "settings.h"
#include "tm_controller.h"
#include "tm_return.h"

// ---- requests to the control task (UI / CLI / radio / web later) ----
enum class ReqType : uint8_t {
    SetMode,         // i = tmc::Mode
    AdjustSetpoint,  // d = delta degC
    SetSetpoint,     // d = degC (clamped 5..25 by the controller)
    StartBoost,      // i = minutes
    StopBoost,
    SetTime,         // u = unix UTC (manual / phone)
    SetParam,        // i = index in kParams, d = value
    SaveNow,         // write settings + learned state to NVS now
    ResetLearning,   // i bit0 = duty, bit1 = CYD sensor offset, bit2 = day profile
    Reboot,          // save, then restart
    FactoryReset,    // erase NVS, then restart
    SetScreen,       // i = timeout s, v[0] = max brightness, v[1] = min brightness, v[2] = auto (<0: keep)
    SetTouchCal,     // v[0..6] = x_min x_max y_min y_max swap invx invy
    Arrive,          // ARRIVO: back to AUTO + forced start (tmc::Controller::arrive)
    SetLimpLevel,    // d = manual duty with no valid temperature: <0 automatic, 0 valve closed, 0.1..0.3
    SetProfile,      // i = heating profile 0 ECO, 1 BALANCED, 2 PERFORMANCE (the three recovery_* together)
    Sim,             // bench simulation (sim.h): i = SimCmd, d = start temperature (NaN = auto) / offset K
    ResumeWindow,    // "window closed": end an open-window pause now
    SetLed,          // v[0] enabled, v[1] bright, v[2] period ms, v[3] pulse ms, v[4] idle, v[5] night dim (<0: keep)
    SetPower,        // v[0] eco CPU 0/1, v[1] Wi-Fi power quarter-dBm 8..78 (<0: keep)
    SetReturn,       // planned return (tm_return.h): u = unix time, i = lead hours (0: keep), d = 1: also go to VIA
    CancelReturn,
    SetApChannel,    // i = Wi-Fi channel now in use: the access point starts there next time
};
enum class SimCmd : int32_t { Stop = 0, StartReal, StartSynthetic, AmbientReal, AmbientSynthetic, Offset };
struct Request {
    ReqType type = ReqType::SaveNow;
    int32_t i = 0;
    uint32_t u = 0;
    double d = 0.0;
    int16_t v[8] = {};
    bool remote = false;    // from the VPS (net.cpp); everything else is somebody in the house
};

// ---- samples from the radio task ----
struct RoomSample {
    uint32_t rx_ms = 0;
    double t_c = 0.0;
    double rh = -1.0;       // -1 = none
    uint8_t role = 0;
};

// ---- time ----
// SdBackup = last time saved on the SD card before a power cut: behind by the length of the cut,
// used only until a real source answers. Values are stored (RTC memory): don't renumber.
enum class TimeSrc : uint8_t { None = 0, NodeRtc = 1, Manual = 2, SdBackup = 3, Ntp = 4 };
// Trust order: None < SdBackup < NodeRtc < Manual (phone / CLI) < Ntp (internet).
inline uint8_t timeRank(TimeSrc s) {
    switch (s) {
        case TimeSrc::SdBackup: return 1;
        case TimeSrc::NodeRtc: return 2;
        case TimeSrc::Manual: return 3;
        case TimeSrc::Ntp: return 4;
        default: return 0;
    }
}
inline const char* timeSrcName(TimeSrc s, bool italian) {
    switch (s) {
        case TimeSrc::Manual: return italian ? "manuale" : "manual/phone";
        case TimeSrc::Ntp: return "internet";
        case TimeSrc::NodeRtc: return italian ? "RTC nodo" : "node RTC";
        case TimeSrc::SdBackup: return italian ? "da SD, circa" : "SD card, approximate";
        default: return "-";
    }
}

// ---- bench simulation (sim.h) ----
enum class SimAmbient : uint8_t { Real = 0, Synthetic = 1 };
struct SimView {
    bool active = false;
    SimAmbient ambient = SimAmbient::Real;
    bool fallback = false;        // REAL asked but the room node is silent: synthetic outdoor
    float offset_k = -20.0f;      // REAL: outdoor = real room + offset
    bool real_ok = false;         // a real room reading in the last 5 min
    float real_c = 0.0f;
    float air_c = 0.0f, sensor_c = 0.0f, mass_c = 0.0f, return_c = 0.0f, out_c = 0.0f, power_w = 0.0f;
    bool valve_open = false;      // model valve (after the 30 s stroke)
    uint32_t elapsed_s = 0, open_s = 0;
    float heat_kwh = 0.0f;
};

// ---- snapshot published by the control task every second ----
struct Snapshot {
    uint32_t seq = 0;
    tmc::Status st;
    Settings cfg;                 // current settings (params, schedule, display, ...)
    tmc::Mode mode = tmc::Mode::Auto;
    bool time_valid = false;
    TimeSrc time_src = TimeSrc::None;
    uint32_t unix_time = 0;
    uint8_t hour = 0, minute = 0;
    bool relay_on = false;
    bool sd_ok = false;
    bool ds18b20_present = false;
    // room node link
    bool node_paired = false;
    int8_t node_rssi = 0;
    uint32_t node_age_s = UINT32_MAX;
    bool pairing_open = false;
    uint32_t req_dropped = 0;     // requests lost because the queue was full
    int8_t light_pct = -1;        // room light 0..100 % from the CYD LDR, -1 = not known yet
    uint16_t light_raw = 0;       // LDR ADC reading (higher = darker)
    const char* reset_reason = "";
    SimView sim;                  // bench simulation state
    radio_base::NodeInfo node;    // room node health (battery, sensor errors, firmware)
    float chip_c = 0.0f;          // ESP32 die temperature (enclosure heat indicator)
    uint16_t cpu_mhz = 0;
    tmc::ReturnPlan ret;          // planned return, at = 0: none
    uint32_t boot = 0;            // boot number of the base (log lines, remote)
};

namespace shared {
void init();
bool postRequest(const Request& r, uint32_t wait_ms = 50);   // any task; web handlers pass 0 (async_tcp must not block)
bool postRoomSample(const RoomSample& s);      // radio task (never waits)
QueueHandle_t requestQueue();
QueueHandle_t sampleQueue();
uint32_t requestsDropped();
// Unix time of the last change made by hand (screen, console, web page); 0 = none since boot.
uint32_t lastLocalChange();
void noteLocalChange(uint32_t unix_utc);       // control task
// Weekly schedule mailbox: the last posted schedule wins.
void postSchedule(const tmc::WeekSchedule& w);
bool takeSchedule(tmc::WeekSchedule* w);       // control task
void publish(const Snapshot& s);               // control task
Snapshot read();                               // any task (copy); seq == 0: no data yet (or lock timeout)
}  // namespace shared
