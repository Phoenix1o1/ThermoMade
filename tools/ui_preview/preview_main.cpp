// UI preview: drives the REAL base UI code (src/base/ui.cpp + ui_menu.cpp) with scripted touches and
// snapshots, and writes what the 320x240 screen shows as PPM images (build.sh converts them to PNG).
#include <Arduino.h>
#include <cmath>
#include "history.h"
#include "net.h"
#include <cstdio>
#include <string>
#include <vector>
#include "LovyanGFX.hpp"
#include "shared.h"
#include "status_text.h"
#include "touch.h"
#include "ui.h"

extern uint32_t g_now_ms;
extern Snapshot g_snap;
extern std::vector<Request> g_requests;
extern TouchPoint g_touch;
extern net::View g_net;
extern net::Shown g_net_cfg;

static std::string g_out = ".";

static void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 15) {
        g_now_ms += 15;
        ui::loop();
    }
}

static void tap(int x, int y, uint32_t hold_ms = 120) {
    g_touch.pressed = true;
    g_touch.x = static_cast<int16_t>(x);
    g_touch.y = static_cast<int16_t>(y);
    run(hold_ms);
    g_touch.pressed = false;
    run(300);
}

// The two Home text lines must fit in one line (FreeSans9pt, 308 px): warn otherwise.
static void checkLines(const char* name) {
    TextLine l;
    statusLine(g_snap, &l);
    if (fonts::FreeSans9pt7b.width(l.txt) > 308) printf("WARNING %s: status line too wide: %s\n", name, l.txt);
    infoLine(g_snap, &l);
    if (fonts::FreeSans9pt7b.width(l.txt) > 308) printf("WARNING %s: info line too wide: %s\n", name, l.txt);
}

static void shot(const char* name) {
    run(300);   // let the 250 ms redraw happen
    checkLines(name);
    const lgfx::LGFX_Device* d = lgfx::g_device;
    const std::string path = g_out + "/" + name + ".ppm";
    FILE* f = fopen(path.c_str(), "wb");
    fprintf(f, "P6\n320 240\n255\n");
    for (int i = 0; i < 320 * 240; ++i) {
        const uint16_t c = d->fb[i];
        const unsigned char rgb[3] = {static_cast<unsigned char>(((c >> 11) & 0x1F) * 255 / 31),
                                      static_cast<unsigned char>(((c >> 5) & 0x3F) * 255 / 63),
                                      static_cast<unsigned char>((c & 0x1F) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("wrote %s\n", path.c_str());
}

static void baseSnapshot() {
    Snapshot& s = g_snap;
    s.seq = 1;
    s.mode = tmc::Mode::Auto;
    s.time_valid = true;
    s.time_src = TimeSrc::NodeRtc;
    s.unix_time = 1794256920;   // 2026-11-09 21:42 CET
    s.hour = 21;
    s.minute = 42;
    s.sd_ok = true;
    s.ds18b20_present = true;
    s.node_paired = true;
    s.node_rssi = -61;
    s.node_age_s = 12;
    s.light_pct = 37;
    s.light_raw = 1830;
    s.reset_reason = "power-on";
    s.chip_c = 52.5f;
    s.cpu_mhz = 240;
    s.node.valid = true;
    s.node.node_type = 1;
    s.node.fw_major = 0;
    s.node.fw_minor = 4;
    s.node.battery_mv = 3950;
    s.node.battery_pct = 87;
    s.node.has_rtc = true;
    s.node.err_total = 3;
    tmc::Status& st = s.st;
    st.fusion.src = tmc::TempSource::Fused;
    st.fusion.t_c = 19.6;
    st.fusion.room_ok = st.fusion.base_ok = true;
    st.fusion.t_room = 19.55;
    st.fusion.rh_room = 41;
    st.fusion.t_base_raw = 21.02;
    st.fusion.offset = 1.38;
    st.fusion.t_base_corr = 19.64;
    st.fusion.offset_learned_s = 5.5 * 3600;
    st.fusion.offset_ready = true;
    st.sp = 20.0;
    st.mode = tmc::Mode::Auto;
    st.period = tmc::Period::Comfort;
    st.u = 0.213;
    st.p = 0.24;
    st.i = 0.18;
    st.valve_open = true;
    st.reason = tmc::ValveReason::Pulse;
    st.next_action_s = 102;
    st.billed_today_s = 34 * 60;
    st.pulses_today = 9;
    st.humidity = tmc::HumidityAdvice::Ok;
    st.dew_point_c = 6.1;
    st.time_valid = true;
    st.uptime_ms = (3 * 3600 + 12 * 60) * 1000ULL;
    st.profile_slots = 30;
}

// 30 h of made-up history (shape only): night 18.5, day 20.0 from 06:30, pulses while below.
static void fakeHistory() {
    const uint32_t now_unix = g_snap.unix_time;
    const uint32_t span_s = 30 * 3600;
    double t = 18.3;
    for (uint32_t k = 0; k <= span_s; k += 10) {
        const uint32_t ts = now_unix - span_s + k;
        const double hod = std::fmod((ts + 3600.0) / 3600.0, 24.0);   // CET
        const double sp = (hod >= 6.5 && hod < 22.5) ? 20.0 : 18.5;
        const bool open = t < sp - 0.1 && (k / 60) % 8 < 3;
        t += open ? 0.0016 : -0.0004;
        history::tick(k * 1000u, true, t, true, sp, open);
    }
}

// A bench simulation 6.5 h into an overnight run (docs/14).
static void fakeSim() {
    SimView& v = g_snap.sim;
    v.active = true;
    v.ambient = SimAmbient::Real;
    v.offset_k = -20.0f;
    v.real_ok = true;
    v.real_c = 19.6f;
    v.air_c = 19.92f;
    v.sensor_c = 19.88f;
    v.mass_c = 18.71f;
    v.return_c = 41.3f;
    v.out_c = -0.4f;
    v.power_w = 2150.0f;
    v.valve_open = true;
    v.elapsed_s = 6 * 3600 + 1800;
    v.open_s = 74 * 60;
    v.heat_kwh = 3.62f;
    g_snap.st.fusion.t_c = 19.88;
}

// Home in a temporary state: apply f to the snapshot, take the shot, restore.
template <typename F>
static void homeState(const char* name, F f) {
    const Snapshot keep = g_snap;
    f(g_snap.st, g_snap);
    run(600);
    shot(name);
    g_snap = keep;
    run(600);
}

static bool lastRequestIs(ReqType t) { return !g_requests.empty() && g_requests.back().type == t; }

int main(int argc, char** argv) {
    if (argc > 1) g_out = argv[1];
    baseSnapshot();
    fakeHistory();
    Settings cfg;
    g_snap.cfg = cfg;
    ui::begin(cfg);
    run(500);
    shot("home_auto");

    // dry air advice
    g_snap.st.humidity = tmc::HumidityAdvice::TooDry;
    g_snap.st.fusion.rh_room = 31;
    shot("home_auto_dry");
    g_snap.st.humidity = tmc::HumidityAdvice::Ok;
    g_snap.st.fusion.rh_room = 41;

    // shower / cooking steam + a manual change in AUTO ("(modif.)" in the top bar)
    homeState("home_steam", [](tmc::Status& st, Snapshot&) {
        st.humidity = tmc::HumidityAdvice::Steam;
        st.fusion.rh_room = 78;
        st.override_active = true;
        st.sp = 21.0;
    });

    // room node battery low
    homeState("home_low_battery", [](tmc::Status& st, Snapshot& s) {
        st.valve_open = false;
        st.next_action_s = 260;
        s.node.valid = true;
        s.node.low_battery = true;
        s.node.battery_pct = 8;
        s.node.battery_mv = 3480;
    });

    // room sensor silent for a while: the last reading is still used ("(stima)")
    homeState("home_held", [](tmc::Status& st, Snapshot& s) {
        st.held = true;
        st.fusion.src = tmc::TempSource::RoomOnly;
        st.fusion.t_c = 19.4;
        st.fusion.rh_room = -1;
        s.node_age_s = 7 * 60;
    });

    // clock not set
    homeState("home_no_time", [](tmc::Status& st, Snapshot& s) {
        s.time_valid = false;
        st.alarms = tmc::kAlarmTimeUnknown;
    });

    // open window: heating paused; the info line is a button
    {
        const Snapshot keep = g_snap;
        g_snap.st.window_open = true;
        g_snap.st.window_left_s = 19 * 60;
        g_snap.st.valve_open = false;
        g_snap.st.next_action_s = UINT32_MAX;
        g_snap.st.fusion.t_c = 18.1;
        run(600);
        shot("home_window");
        g_requests.clear();
        tap(160, 172);   // "Tocca qui per riprendere il riscaldamento"
        printf("window tap -> ResumeWindow posted: %s\n", lastRequestIs(ReqType::ResumeWindow) ? "yes" : "NO");
        shot("home_window_tapped");
        g_snap = keep;
        run(3000);
        g_requests.clear();
        tap(160, 172);   // same place, nothing to resume: no request
        printf("info tap without a pause -> requests: %zu (expect 0)\n", g_requests.size());
    }

    // no valid temperature (LIMP): -/+ pick the manual level
    {
        const Snapshot keep = g_snap;
        g_snap.st.limp = true;
        g_snap.st.u = 0.15;
        g_snap.st.limp_level = -1.0;
        g_snap.st.fusion.src = tmc::TempSource::None;
        g_snap.st.fusion.rh_room = -1;
        g_snap.st.alarms = tmc::kAlarmNoSensor | tmc::kAlarmRoomLost;
        g_snap.st.reason = tmc::ValveReason::Limp;
        shot("home_limp");
        // the learned day profile drives the blind duty
        g_snap.st.limp_profile = true;
        g_snap.st.profile_slots = 48;
        g_snap.st.u = 0.22;
        run(600);
        shot("home_limp_profile");
        g_snap.st.limp_profile = false;
        g_snap.st.u = 0.15;
        run(600);
        g_requests.clear();
        tap(213, 104);   // - : 15 % -> 10 %
        tap(213, 104);   // - : 10 % -> OFF
        printf("LIMP requests: %zu, last level %.2f\n", g_requests.size(), g_requests.empty() ? -9.0 : g_requests.back().d);
        g_snap.st.limp_level = 0.0;
        g_snap.st.u = 0.0;
        g_snap.st.valve_open = false;
        g_snap.st.next_action_s = UINT32_MAX;
        shot("home_limp_off");
        g_snap = keep;
        run(3000);
    }

    // lock timeout: a snapshot with seq 0 must not reach -/+ (the last good one is used)
    {
        const Snapshot keep = g_snap;
        g_snap = Snapshot();   // seq 0, defaults (sp 0, mode AUTO)
        g_requests.clear();
        tap(213, 104);
        printf("minus on a seq-0 snapshot -> %zu request(s), setpoint %.1f (expect 19.5, never 5)\n", g_requests.size(),
               g_requests.empty() ? -1.0 : g_requests.back().d);
        g_snap = keep;
        run(3000);
    }

    // house empty: VIA -> the 4th button becomes ARRIVO
    g_snap.mode = g_snap.st.mode = tmc::Mode::Away;
    g_snap.st.sp = 7.0;
    g_snap.st.fusion.t_c = 8.4;
    g_snap.st.valve_open = false;
    g_snap.st.next_action_s = UINT32_MAX;
    shot("home_via");

    // ARRIVO pressed: the UI posts Request::Arrive
    g_requests.clear();
    tap(280, 213);
    printf("requests after ARRIVO tap: %zu (type %d)\n", g_requests.size(),
           g_requests.empty() ? -1 : static_cast<int>(g_requests[0].type));
    g_snap.mode = g_snap.st.mode = tmc::Mode::Auto;
    g_snap.st.sp = 20.0;
    g_snap.st.arrival = true;
    g_snap.st.arrival_left_s = 52 * 60;
    g_snap.st.valve_open = true;
    g_snap.st.reason = tmc::ValveReason::Arrival;
    g_snap.st.next_action_s = UINT32_MAX;
    g_snap.st.recovering = true;
    shot("home_arrivo");

    // OFF button: first tap arms it
    tap(200, 12);
    shot("home_off_confirm");
    run(3500);

    // heating off
    homeState("home_off", [](tmc::Status& st, Snapshot& s) {
        s.mode = st.mode = tmc::Mode::Off;
        st.heating_enabled = false;
        st.arrival = false;
        st.valve_open = false;
        st.next_action_s = UINT32_MAX;
        st.sp = 7.0;
    });

    // graph: tap the big temperature, then the range buttons
    tap(80, 70);
    shot("graph_6h");
    tap(27, 224);
    shot("graph_1h");
    tap(292, 224);
    shot("graph_48h");
    tap(298, 14);                     // X: back to Home
    shot("home_after_graph");

    // hidden settings: long-press the clock
    g_snap.st.arrival = false;
    tap(290, 12, 2300);
    static const char* kNames[] = {"menu_1_stato",   "menu_2_ora",          "menu_3_temperature", "menu_4_orario",
                                   "menu_5_sensori", "menu_6_schermo",      "menu_7_led",         "menu_8_avanzate",
                                   "menu_9_simulazione", "menu_10_sistema", "menu_11_manutenzione",
                                   "menu_12_ritorno", "menu_13_rete"};
    const int kN = sizeof kNames / sizeof kNames[0];
    for (int p = 0; p < kN; ++p) {
        shot(kNames[p]);
        if (p == 3) {                 // ORARIO: an edit, then ">" warns once about the unsaved change
            tap(290, 56);
            tap(252, 16);
            shot("menu_4_orario_non_salvato");
        }
        if (p == 6) {                 // LED E RISPARMIO: second half
            tap(240, 216);
            shot("menu_7_led_risparmio");
            tap(80, 216);
        }
        if (p == 7) {                 // AVANZATE: also the second list page
            tap(240, 216);
            shot("menu_8_avanzate_p2");
        }
        if (p == 8) {                 // SIMULAZIONE: the same page while a bench simulation runs
            const Snapshot keep = g_snap;
            fakeSim();
            run(600);
            shot("menu_9_simulazione_attiva");
            g_snap = keep;
            run(600);
        }
        if (p == 9) {                 // SISTEMA: first tap on RIAVVIA asks for confirmation; forced hour running
            tap(240, 216);
            shot("menu_10_sistema_conferma");
            run(3500);
            const Snapshot keep = g_snap;
            g_snap.st.boost = true;
            g_snap.st.boost_left_s = 42 * 60;
            g_snap.node.low_battery = true;
            g_snap.node.battery_pct = 8;
            g_snap.node.battery_mv = 3480;
            run(600);
            shot("menu_10_sistema_forzato");
            g_snap = keep;
            run(600);
        }
        if (p == 10) {                // MANUTENZIONE: AGGIORNA SENSORE needs two taps
            g_requests.clear();
            tap(240, 96);
            shot("menu_11_manutenzione_conferma");
            tap(240, 96);
            shot("menu_11_manutenzione_sensore");
        }
        if (p == 11) {                // RITORNO: hour selected, then stored
            tap(240, 136);
            const Snapshot keep = g_snap;
            g_snap.ret.at = g_snap.unix_time + 4 * 86400;
            run(600);
            shot("menu_12_ritorno_impostato");
            g_snap = keep;
        }
        if (p == 12) {                // RETE: connected
            g_net_cfg.enabled = g_net_cfg.ready = true;
            snprintf(g_net_cfg.ssid[0], 33, "Ripetitore 4G");
            snprintf(g_net_cfg.host, 65, "casa.example.org");
            g_net.state = net::State::Online;
            snprintf(g_net.ssid, 33, "Ripetitore 4G");
            g_net.rssi = -71;
            g_net.online_s = 1980;
            g_net.sent_kb = 412;
            run(600);
            shot("menu_13_rete_collegata");
        }
        if (p < kN - 1) tap(252, 16); // ">"
    }
    tap(298, 16);                     // X: back to Home
    shot("home_after_menu");

    {   // VIA with a planned return
        const Snapshot keep = g_snap;
        g_snap.mode = tmc::Mode::Away;
        g_snap.st.sp = 7.0;
        g_snap.st.valve_open = false;
        g_snap.st.next_action_s = UINT32_MAX;
        g_snap.ret.at = g_snap.unix_time + 11 * 86400;
        run(600);
        shot("home_via_ritorno");
        g_snap = keep;
        run(600);
    }

    // bench simulation running: purple banner on Home
    fakeSim();
    run(600);
    shot("home_simulazione");
    printf("requests posted during the run: %zu\n", g_requests.size());
    return 0;
}
