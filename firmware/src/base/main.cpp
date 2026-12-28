// TermoMade base station — CYD ESP32-2432S028 (2-USB variant).
//
// Tasks
//   control (core 1, prio 3, 1 Hz, task watchdog 10 s): requests -> controller -> relay,
//            sensors, persistence, snapshot, log lines. The ONLY writer of the relay pin.
//   radio   (core 0, prio 4): ESP-NOW (radio_base.cpp)
//   logger  (core 0, prio 1): SD card (logger.cpp)
//   loop()  (core 1, prio 1, loop watchdog): display, touch, serial console
//
// Boot order matters: the relay output is forced inactive before anything else, and the
// controller starts in the OFF_MIN lockout (hard rule 1: a reboot never reopens early).
#include <Arduino.h>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include "base_config.h"
#include "cli.h"
#include "fw_update.h"
#include "history.h"
#include "light.h"
#include "logger.h"
#include "net.h"
#include "param_table.h"
#include "radio_base.h"
#include "relay.h"
#include "settings.h"
#include "shared.h"
#include "sim.h"
#include "tm_netkey.h"
#include "temp_local.h"
#include "timekeeper.h"
#include "tm_protocol.h"
#include "ui.h"
#include "web.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef TM_AP_PASS
#define TM_AP_PASS "termomade"
#define TM_AP_PASS_IS_DEFAULT 1
#endif

namespace {

tmc::Controller g_ctl;
Settings g_cfg;                  // owned by the control task after setup()
const char* g_reset_str = "";
bool g_cfg_dirty = false;
uint32_t g_cfg_dirty_ms = 0;
uint32_t g_persist_ms = 0;
uint32_t g_log_ms = 0;
uint32_t g_seq = 0;
tmc::PersistentState g_sim_saved_ps;   // learned state when the simulation started (sim.h)
tmc::DayProfile::Data g_sim_saved_prof;
bool g_persist_soon = false;           // a valve close / day change: save the counters within a minute
uint32_t g_persist_soon_ms = 0;
uint32_t g_profile_ms = 0;
bool g_node_err_logged = false;        // node sensor error already reported
uint32_t g_node_boot_seen = 0;
uint32_t g_boot = 0;                   // boot number of the base (log column)
tmc::ReturnPlanner g_return;           // planned return (docs/17 §6)

// While a bench simulation runs, NVS keeps the LEARNED state from before it: model samples must
// not teach the real room (and a reboot during the simulation finds the real values). The billed
// counters are live, though: the relay is real, so its time is real (bench run 1 lost 2 h of
// counters because the whole frozen state was saved).
tmc::PersistentState persistentToSave() {
    tmc::PersistentState ps = g_ctl.persistent();
    if (sim::active()) {
        ps.i_comfort = g_sim_saved_ps.i_comfort;
        ps.i_away = g_sim_saved_ps.i_away;
        ps.base_offset = g_sim_saved_ps.base_offset;
        ps.offset_learned_s = g_sim_saved_ps.offset_learned_s;
    }
    return ps;
}
const tmc::DayProfile::Data& profileToSave() { return sim::active() ? g_sim_saved_prof : g_ctl.dayProfile().data(); }

void simCommand(const Request& r, uint32_t now) {
    char line[96];
    switch (static_cast<SimCmd>(r.i)) {
        case SimCmd::StartReal:
        case SimCmd::StartSynthetic: {
            const SimAmbient a = static_cast<SimCmd>(r.i) == SimCmd::StartReal ? SimAmbient::Real : SimAmbient::Synthetic;
            if (!sim::active()) {
                g_sim_saved_ps = g_ctl.persistent();
                g_sim_saved_prof = g_ctl.dayProfile().data();
            }
            g_ctl.forgetRoom();   // the model takes over from its own first sample
            sim::start(a, r.d, now);
            const SimView v = sim::view(now);
            snprintf(line, sizeof line, "SIM start: ambient %s, room %.1f C, outdoor %.1f C",
                     a == SimAmbient::Real ? "real" : "synthetic", static_cast<double>(v.air_c), static_cast<double>(v.out_c));
            break;
        }
        case SimCmd::Stop: {
            if (!sim::active()) return;
            const SimView v = sim::view(now);
            sim::stop();
            g_ctl.restoreLearned(g_sim_saved_ps);   // forget what the model room taught
            g_ctl.restoreDayProfile(g_sim_saved_prof);
            g_ctl.forgetRoom();                     // no model reading may steer the real valve
            snprintf(line, sizeof line, "SIM stop after %.1f h: valve open %lu min, %.1f kWh (learned state restored)",
                     v.elapsed_s / 3600.0, static_cast<unsigned long>(v.open_s / 60u), static_cast<double>(v.heat_kwh));
            break;
        }
        case SimCmd::AmbientReal:
        case SimCmd::AmbientSynthetic: {
            const bool real = static_cast<SimCmd>(r.i) == SimCmd::AmbientReal;
            sim::setAmbient(real ? SimAmbient::Real : SimAmbient::Synthetic);
            snprintf(line, sizeof line, "SIM ambient %s", real ? "real" : "synthetic");
            break;
        }
        case SimCmd::Offset:
            sim::setOffset(r.d);
            snprintf(line, sizeof line, "SIM real-ambient offset %.0f K", static_cast<double>(sim::view(now).offset_k));
            break;
        default: return;
    }
    Serial.printf("[sim] %s\n", line);
    logger::text(line, timekeeper::now());
}

const char* resetReason(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "PANIC";
        case ESP_RST_INT_WDT: return "INT-WDT";
        case ESP_RST_TASK_WDT: return "TASK-WDT";
        case ESP_RST_WDT: return "WDT";
        case ESP_RST_DEEPSLEEP: return "deep-sleep";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        case ESP_RST_SDIO: return "sdio";
        default: return "unknown";
    }
}

const char* eventName(tmc::EventType t) {
    switch (t) {
        case tmc::EventType::ValveOpen: return "OPEN";
        case tmc::EventType::ValveClose: return "CLOSE";
        case tmc::EventType::ModeChange: return "mode";
        case tmc::EventType::SetpointChange: return "setpoint";
        case tmc::EventType::SourceChange: return "source";
        case tmc::EventType::LimpEnter: return "LIMP on";
        case tmc::EventType::LimpExit: return "LIMP off";
        case tmc::EventType::AlarmOn: return "alarm on";
        case tmc::EventType::AlarmOff: return "alarm off";
        case tmc::EventType::DayRollover: return "day";
        case tmc::EventType::Boot: return "boot";
        case tmc::EventType::Arrival: return "arrival";
        case tmc::EventType::Window: return "window";
    }
    return "?";
}

void printEvent(const tmc::Event& e) {
    Serial.printf("[ev %7lus] %-9s a=%u b=%u x=%.3f y=%.2f", static_cast<unsigned long>(e.uptime_ms / 1000u),
                  eventName(e.type), e.a, e.b, static_cast<double>(e.x), static_cast<double>(e.y));
    if (e.type == tmc::EventType::ValveOpen || e.type == tmc::EventType::ValveClose)
        Serial.printf("  (%s)", tmc::toString(static_cast<tmc::ValveReason>(e.a)));
    Serial.println();
}

void markDirty(uint32_t now) {
    g_cfg_dirty = true;
    g_cfg_dirty_ms = now;
}

void saveAll() {
    g_cfg.params = g_ctl.params();
    g_cfg.schedule = g_ctl.schedule();
    g_cfg.mode = g_ctl.mode();
    const bool a = settings::save(g_cfg);
    const bool b = settings::savePersistent(persistentToSave());
    const bool c = settings::saveProfile(profileToSave());
    g_cfg_dirty = false;
    Serial.printf("[nvs] settings %s, learned state %s, day profile %s\n", a ? "saved" : "SAVE FAILED",
                  b ? "saved" : "SAVE FAILED", c ? "saved" : "SAVE FAILED");
}

[[noreturn]] void restart(const char* why) {
    Serial.printf("[sys] restart: %s\n", why);
    logger::text(why, timekeeper::now());
    Serial.flush();
    vTaskDelay(pdMS_TO_TICKS(300));   // let the logger write the line
    // GPIO reset releases the relay input; the external pull resistor keeps it inactive.
    esp_restart();
}

void saveReturn() {
    settings::saveReturn(g_return.plan());
}

// Changes of the heating made by a person or from outside (not settings, not the clock).
bool isHeatingChange(ReqType t) {
    switch (t) {
        case ReqType::SetMode: case ReqType::AdjustSetpoint: case ReqType::SetSetpoint: case ReqType::StartBoost:
        case ReqType::StopBoost: case ReqType::Arrive: case ReqType::SetLimpLevel: case ReqType::ResumeWindow:
        case ReqType::SetReturn: case ReqType::CancelReturn: return true;
        default: return false;
    }
}

// Planned return: starts the heating in time, or goes back to VIA when nobody came.
void stepReturn() {
    const tmc::ReturnAct a = g_return.step(timekeeper::now(), timekeeper::valid(), g_ctl.mode());
    if (a == tmc::ReturnAct::None) return;
    if (a == tmc::ReturnAct::Start) g_ctl.startReturn();
    if (a == tmc::ReturnAct::GiveUp) g_ctl.setMode(tmc::Mode::Away);
    saveReturn();
    logger::text(a == tmc::ReturnAct::Start ? "planned return: heating starts"
                 : a == tmc::ReturnAct::GiveUp ? "planned return: nobody came in 24 h; back to VIA"
                                               : "planned return dropped (house not on VIA or time passed)", timekeeper::now());
}

void handleRequest(const Request& r, uint32_t now) {
    if (isHeatingChange(r.type)) {
        if (!r.remote) shared::noteLocalChange(timekeeper::now());   // an older remote request loses
        if (r.type != ReqType::SetReturn && g_return.plan().started) {
            g_return.touched();
            saveReturn();
        }
    }
    switch (r.type) {
        case ReqType::SetMode:
            if (r.i >= 0 && r.i <= 4) g_ctl.setMode(static_cast<tmc::Mode>(r.i));
            break;
        case ReqType::AdjustSetpoint: g_ctl.adjustSetpoint(r.d); break;
        case ReqType::SetSetpoint: g_ctl.setSetpoint(r.d); break;
        case ReqType::StartBoost:
            if (r.i >= 1 && r.i <= 240) g_ctl.startBoost(static_cast<uint16_t>(r.i));
            break;
        case ReqType::StopBoost: g_ctl.stopBoost(); break;
        case ReqType::SetTime:
            if (timekeeper::offer(TimeSrc::Manual, r.u)) logger::text("time set manually", r.u);
            break;
        case ReqType::SetParam:
            if (r.i >= 0 && r.i < kParamCount) {
                tmc::ControlParams p = g_ctl.params();
                setParam(p, r.i, r.d);
                g_ctl.setParams(p);   // sanitized inside
                g_cfg.params = g_ctl.params();
                markDirty(now);
                Serial.printf("[cfg] %s = %.4g\n", kParams[r.i].name, getParam(g_cfg.params, r.i));
            }
            break;
        case ReqType::SetProfile:
            if (r.i >= 0 && r.i <= 2) {
                tmc::ControlParams p = g_ctl.params();
                applyProfile(p, r.i);
                g_ctl.setParams(p);
                g_cfg.params = g_ctl.params();
                markDirty(now);
                Serial.printf("[cfg] heating profile %ld\n", static_cast<long>(r.i));
            }
            break;
        case ReqType::SaveNow: saveAll(); break;
        case ReqType::ResetLearning: {
            const bool duty = (r.i & 1) != 0, off = (r.i & 2) != 0, prof = (r.i & 4) != 0;
            g_ctl.resetLearning(duty, off, prof);
            if (sim::active()) {   // also forget it in the state that comes back at 'sim stop'
                if (duty) g_sim_saved_ps.i_comfort = g_sim_saved_ps.i_away = -1.0;
                if (off) g_sim_saved_ps.base_offset = g_sim_saved_ps.offset_learned_s = 0.0;
                if (prof) g_sim_saved_prof = tmc::DayProfile().data();
            }
            settings::savePersistent(persistentToSave());
            settings::saveProfile(profileToSave());
            char line[64];
            snprintf(line, sizeof line, "learning reset:%s%s%s", duty ? " duty" : "", off ? " offset" : "", prof ? " profile" : "");
            logger::text(line, timekeeper::now());
            break;
        }
        case ReqType::Reboot:
            saveAll();
            restart("reboot requested");
        case ReqType::FactoryReset:
            settings::factoryReset();
            restart("factory reset");
        case ReqType::SetScreen:
            if (r.i >= 10 && r.i <= 255) g_cfg.screen_timeout_s = static_cast<uint8_t>(r.i);
            if (r.v[0] >= 10 && r.v[0] <= 255) g_cfg.brightness = static_cast<uint8_t>(r.v[0]);
            if (r.v[1] >= 1 && r.v[1] <= 255) g_cfg.brightness_min = static_cast<uint8_t>(r.v[1]);
            if (r.v[2] >= 0) g_cfg.auto_brightness = r.v[2] ? 1 : 0;
            if (g_cfg.brightness_min > g_cfg.brightness) g_cfg.brightness_min = g_cfg.brightness;
            markDirty(now);
            break;
        case ReqType::Arrive:
            g_ctl.arrive();
            logger::text("ARRIVO pressed", timekeeper::now());
            break;
        case ReqType::SetLimpLevel: {
            g_ctl.setLimpLevel(r.d);
            char line[48];
            if (r.d < 0) snprintf(line, sizeof line, "no sensor: manual level auto");
            else snprintf(line, sizeof line, "no sensor: manual level %.0f%%", r.d * 100.0);
            logger::text(line, timekeeper::now());
            break;
        }
        case ReqType::Sim: simCommand(r, now); break;
        case ReqType::ResumeWindow:
            g_ctl.resumeWindow();
            logger::text("window pause ended by the user", timekeeper::now());
            break;
        case ReqType::SetLed:
            if (r.v[0] >= 0) g_cfg.led.enabled = r.v[0] ? 1 : 0;
            if (r.v[1] >= 1 && r.v[1] <= 255) g_cfg.led.bright = static_cast<uint8_t>(r.v[1]);
            if (r.v[2] >= 400 && r.v[2] <= 10000) g_cfg.led.period_ms = static_cast<uint16_t>(r.v[2]);
            if (r.v[3] >= 100 && r.v[3] <= 10000) g_cfg.led.pulse_ms = static_cast<uint16_t>(r.v[3]);
            if (r.v[4] >= 0) g_cfg.led.idle = r.v[4] ? 1 : 0;
            if (r.v[5] >= 0) g_cfg.led.night_dim = r.v[5] ? 1 : 0;
            if (g_cfg.led.pulse_ms > g_cfg.led.period_ms) g_cfg.led.pulse_ms = g_cfg.led.period_ms;
            markDirty(now);
            break;
        case ReqType::SetPower:
            if (r.v[0] >= 0) g_cfg.eco_cpu = r.v[0] ? 1 : 0;
            if (r.v[1] >= 8 && r.v[1] <= 78) {
                g_cfg.wifi_tx_qdbm = static_cast<uint8_t>(r.v[1]);
                radio_base::setTxPower(g_cfg.wifi_tx_qdbm);
            }
            markDirty(now);
            break;
        case ReqType::SetReturn:
            if (g_return.set(r.u, timekeeper::now(), static_cast<uint8_t>(r.i < 0 || r.i > 255 ? 0 : r.i))) {
                if (r.d == 1.0 && g_ctl.mode() != tmc::Mode::Off) g_ctl.setMode(tmc::Mode::Away);
                saveReturn();
                logger::text(r.remote ? "planned return set (remote)" : "planned return set", timekeeper::now());
            }
            break;
        case ReqType::CancelReturn:
            if (g_return.plan().at) {
                g_return.cancel();
                saveReturn();
                logger::text("planned return cancelled", timekeeper::now());
            }
            break;
        case ReqType::SetApChannel:
            if (r.i >= 1 && r.i <= 13 && g_cfg.ap_channel != r.i) {
                g_cfg.ap_channel = static_cast<uint8_t>(r.i);
                markDirty(now);
            }
            break;
        case ReqType::SetTouchCal: {
            TouchCal c;
            c.x_min = r.v[0];
            c.x_max = r.v[1];
            c.y_min = r.v[2];
            c.y_max = r.v[3];
            c.swap_xy = r.v[4] ? 1 : 0;
            c.invert_x = r.v[5] ? 1 : 0;
            c.invert_y = r.v[6] ? 1 : 0;
            if (c.x_min != c.x_max && c.y_min != c.y_max) {
                g_cfg.touch = c;
                markDirty(now);
            }
            break;
        }
    }
}

Snapshot buildSnapshot(uint32_t now) {
    Snapshot s;
    s.seq = ++g_seq;
    s.st = g_ctl.status();
    s.cfg = g_cfg;
    s.mode = g_ctl.mode();
    s.time_valid = timekeeper::valid();
    s.time_src = timekeeper::source();
    s.unix_time = timekeeper::now();
    timekeeper::wall(&s.hour, &s.minute);
    s.relay_on = Relay::isOn();
    s.sd_ok = logger::sdOk();
    s.ds18b20_present = temp_local::present();
    s.node_paired = radio_base::roomPaired();
    s.node_rssi = radio_base::roomRssi();
    s.node_age_s = radio_base::roomAgeS();
    s.pairing_open = radio_base::pairingOpen();
    s.req_dropped = shared::requestsDropped();
    s.light_pct = light::pct();
    s.light_raw = light::raw();
    s.reset_reason = g_reset_str;
    s.sim = sim::view(now);
    radio_base::roomInfo(&s.node);
    s.chip_c = temperatureRead();
    s.cpu_mhz = static_cast<uint16_t>(getCpuFrequencyMhz());
    s.ret = g_return.plan();
    s.boot = g_boot;
    return s;
}

void controlTask(void*) {
    esp_task_wdt_add(nullptr);
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(cfg::kControlPeriodMs));
        const uint32_t now = millis();

        // 1. user requests (UI, console; web later)
        Request rq;
        while (xQueueReceive(shared::requestQueue(), &rq, 0) == pdTRUE) handleRequest(rq, now);
        tmc::WeekSchedule w;
        if (shared::takeSchedule(&w)) {
            g_ctl.setSchedule(w);
            g_cfg.schedule = g_ctl.schedule();
            markDirty(now);
            logger::text("schedule changed", timekeeper::now());
        }
        if (g_ctl.mode() != g_cfg.mode) {          // mode is remembered across reboots
            g_cfg.mode = g_ctl.mode();
            markDirty(now);
        }
        if (g_ctl.paramsChanged()) {               // setpoint of a manual mode changed
            g_cfg.params = g_ctl.params();
            markDirty(now);
        }

        stepReturn();

        // 2. sensors
        RoomSample rs;
        while (xQueueReceive(shared::sampleQueue(), &rs, 0) == pdTRUE) {
            if (rs.role != tmp::kRoleRoom) continue;
            sim::onRealRoom(now, rs.t_c, rs.rh);              // REAL ambient of a simulation
            if (!sim::active()) g_ctl.onRoomSample(now, rs.t_c, rs.rh);
        }
        bool ok = false;
        double t = 0.0;
        if (temp_local::poll(now, &ok, &t) && !sim::active()) g_ctl.onBaseSample(now, ok, t);
        double sim_t = 0.0, sim_rh = -1.0;
        if (sim::roomDue(now, &sim_t, &sim_rh)) g_ctl.onRoomSample(now, sim_t, sim_rh);   // the model room

        // 3. control step -> relay (the only place the relay is written after setup)
        tmc::ControllerInputs in;
        in.now_ms = now;
        in.wall = timekeeper::wall();
        // CYD self-heating: screen on now or within the last 5 min. Signed difference: the UI task
        // may have stamped a time slightly later than this tick's `now`.
        // (unsigned elapsed time: stays "long ago" for 49 days. A stamp slightly in the future,
        // written by the UI task after this tick started, also counts as "just now".)
        const uint32_t since_screen = now - ui::lastScreenOnMs();
        in.base_disturbed = ui::screenOn() || since_screen < cfg::kScreenDisturbHoldMs || since_screen > 0xFFFF0000u;
        in.plant_on = true;   // central plant hours gate: not configured yet (docs/10)
        Relay::set(g_ctl.update(in));
        sim::advance(now, Relay::isOn(), in.wall);   // the model answers to the real relay

        // 4. events -> console + SD
        tmc::Event ev;
        while (g_ctl.popEvent(ev)) {
            printEvent(ev);
            logger::event(ev, timekeeper::now());
            // billed time must survive a power cut: save the counters soon after every close
            if (ev.type == tmc::EventType::ValveClose || ev.type == tmc::EventType::DayRollover) {
                if (!g_persist_soon) g_persist_soon_ms = now;
                g_persist_soon = true;
            }
        }

        // 5. persistence
        if (g_cfg_dirty && now - g_cfg_dirty_ms >= cfg::kSettingsDebounceMs) saveAll();
        if (now - g_persist_ms >= cfg::kPersistEveryMs || (g_persist_soon && now - g_persist_soon_ms >= cfg::kPersistSoonMs)) {
            g_persist_ms = now;
            g_persist_soon = false;
            settings::savePersistent(persistentToSave());
        }
        if (now - g_profile_ms >= cfg::kProfileSaveMs) {   // the profile changes once per half hour
            g_profile_ms = now;
            settings::saveProfile(profileToSave());
        }

        // 6. snapshot for UI / radio / console, log line every minute
        const Snapshot snap = buildSnapshot(now);
        shared::publish(snap);
        // a new firmware that got this far (control loop running) is confirmed after 2 min
        fw_update::confirmIfHealthy(static_cast<uint32_t>(snap.st.uptime_ms / 1000u), true);
        // room node health in the event log (also during a simulation: run 1 missed a 16 h outage)
        if (snap.node.valid) {
            const bool err = snap.node.sensor_error;
            if (err != g_node_err_logged) {
                g_node_err_logged = err;
                logger::text(err ? "room node: SENSOR ERROR (frames arrive without a reading)" : "room node: sensor ok again",
                             timekeeper::now());
                Serial.printf("[node] sensor %s\n", err ? "ERROR" : "ok again");
            }
            if (g_node_boot_seen != 0 && snap.node.boot != g_node_boot_seen) {
                char line[64];
                snprintf(line, sizeof line, "room node restarted (boot %lu, fw %u.%u)", static_cast<unsigned long>(snap.node.boot),
                         snap.node.fw_major, snap.node.fw_minor);
                logger::text(line, timekeeper::now());
            }
            g_node_boot_seen = snap.node.boot;
        }
        history::tick(now, snap.st.fusion.src != tmc::TempSource::None, snap.st.fusion.t_c, snap.st.heating_enabled,
                      snap.st.sp, snap.st.valve_open);
        if (now - g_log_ms >= cfg::kLogEveryMs) {
            g_log_ms = now;
            logger::sample(snap);
        }

        esp_task_wdt_reset();
    }
}

void setupWatchdog() {
    esp_task_wdt_config_t wc = {};
    wc.timeout_ms = cfg::kTaskWdtMs;
    wc.idle_core_mask = 0;        // watch our tasks explicitly, not the idle tasks
    wc.trigger_panic = true;      // hang -> reboot -> relay released -> boot lockout
    if (esp_task_wdt_reconfigure(&wc) != ESP_OK) esp_task_wdt_init(&wc);
}

}  // namespace

void setup() {
    Relay::begin();   // FIRST: relay inactive (valve CLOSE) before anything else runs

    Serial.setTxBufferSize(1024);
    Serial.setRxBufferSize(1024);   // console 'put' lines are ~540 characters (tools/bench/push_sd.py)
    Serial.begin(115200);
    const esp_reset_reason_t rr = esp_reset_reason();
    g_reset_str = resetReason(rr);
    Serial.printf("\n\nTermoMade base fw %d.%d  reset: %s\n", TM_FW_MAJOR, TM_FW_MINOR, resetReason(rr));

    shared::init();
    g_cfg = settings::load();
    tmc::PersistentState ps;
    if (!settings::loadPersistent(&ps)) {
        ps = tmc::PersistentState{};
        Serial.println("[nvs] no learned state: starting from I0");
    }
    tmc::DayProfile::Data prof;
    const bool have_prof = settings::loadProfile(&prof);
    timekeeper::begin();

    ui::begin(g_cfg);
    ui::colorTest();             // red | green | blue: wrong order -> flip TM_LCD_BGR / TM_LCD_INVERT
    delay(1500);

    temp_local::begin();

    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char ssid[33];
#ifdef TM_AP_SSID
    snprintf(ssid, sizeof ssid, "%s", TM_AP_SSID);
#else
    snprintf(ssid, sizeof ssid, "TermoMade-%02X%02X", mac[4], mac[5]);
#endif
#ifdef TM_AP_PASS_IS_DEFAULT
    Serial.println("[wifi] WARNING: default AP password - create include/secrets.h (see secrets.h.example)");
#endif
#ifdef TM_NET_KEY_IS_DEFAULT
    Serial.println("[radio] WARNING: default radio key - set TM_NET_KEY in include/secrets.h (base AND sensors)");
#endif
    radio_base::begin(g_cfg.net_id, g_cfg.ap_channel, ssid, TM_AP_PASS);
    radio_base::setTxPower(g_cfg.wifi_tx_qdbm);
    web::begin();

    g_boot = settings::nextBoot();
    logger::begin(g_boot);
    char line[96];
    snprintf(line, sizeof line, "boot %lu fw %d.%d reset %s", static_cast<unsigned long>(g_boot), TM_FW_MAJOR, TM_FW_MINOR,
             resetReason(rr));
    logger::text(line, timekeeper::now());

    // controller: starts in lockout (OFF_MIN from now) whatever the reset reason
    g_ctl.begin(millis(), g_cfg.params, g_cfg.schedule, ps, g_cfg.mode, /*start_unlocked=*/false);
    if (have_prof) g_ctl.restoreDayProfile(prof);
    tmc::ReturnPlan plan;
    if (settings::loadReturn(&plan)) g_return.restore(plan);
    if (g_return.plan().started && g_ctl.mode() == tmc::Mode::Auto) g_ctl.startReturn();   // restarted while warming up
    Serial.printf("[profile] day profile: %d of 48 half hours known\n", g_ctl.dayProfile().slotsKnown(g_cfg.params.profile_min_days));
    g_cfg.params = g_ctl.params();
    g_cfg.schedule = g_ctl.schedule();
    g_persist_ms = g_log_ms = g_profile_ms = millis();
    shared::publish(buildSnapshot(millis()));

    setupWatchdog();
    radio_base::startTask();
    xTaskCreatePinnedToCore(controlTask, "control", 8192, nullptr, 3, nullptr, 1);
    net::begin(g_boot, rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT ||
                           rr == ESP_RST_BROWNOUT);   // does nothing unless switched on
    enableLoopWDT();             // UI/console hang -> reboot as well
    Serial.println("ready. Type 'help'.");
}

void loop() {
    ui::loop();
    cli::loop();
    // ~60 Hz touch sampling while the screen is on; 30 ms (33 Hz: wake-up touch and the LED's
    // heartbeat still smooth) while it is off, so the CPU idles more (power saving, docs/07)
    vTaskDelay(pdMS_TO_TICKS(ui::screenOn() ? 15 : 30));
}
