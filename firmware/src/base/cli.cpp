#include "cli.h"
#include <Arduino.h>
#include <cmath>
#include <time.h>
#include "base_config.h"
#include "fw_update.h"
#include "led.h"
#include "light.h"
#include "logger.h"
#include "net.h"
#include "param_table.h"
#include "radio_base.h"
#include "shared.h"
#include "tm_protocol.h"
#include "ui.h"
#include "web.h"

namespace {

char g_line[640];   // 'P' lines of tools/bench/push_sd.py: 256 bytes as hex + header
size_t g_len = 0;
bool g_overflow = false;

const char* kAlarmNames[] = {"room-lost", "base-lost", "no-sensor", "disagree", "time-unknown", "cont-on", "budget"};
const char* kDayNames[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};

void post(ReqType t, int32_t i = 0, double d = 0.0, uint32_t u = 0) {
    Request r;
    r.type = t;
    r.i = i;
    r.d = d;
    r.u = u;
    if (!shared::postRequest(r)) Serial.println("ERR request queue full, try again");
}

bool parseDouble(const char* s, double* out) {
    if (!s) return false;
    char* end = nullptr;
    const double v = strtod(s, &end);
    if (end == s || *end != 0 || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

bool parseLong(const char* s, long* out) {
    if (!s) return false;
    char* end = nullptr;
    const long v = strtol(s, &end, 10);
    if (end == s || *end != 0) return false;
    *out = v;
    return true;
}

void help() {
    Serial.println(
        "TermoMade base console\n"
        "  status | params | get <name> | set <name> <value> | ldr (light sensor pin)\n"
        "  sim start real|synth [start C] | stop | real | synth | offset <K>   (bench simulation, docs/14)\n"
        "  mode auto|comfort|night|away|off      sp <degC>      boost <min>|off\n"
        "  arrive   (ARRIVO: back to AUTO + forced heating, see 'get arrival_force_min')\n"
        "  limp auto|<0..30 %>   (no valid temperature: manual heat level, 0 = valve closed)\n"
        "  time YYYY-MM-DD HH:MM[:SS]            (local time, Europe/Rome)\n"
        "  sched | sched default | sched <all|wk|we|mon..sun> HH:MM=C|N [HH:MM=C|N ...]\n"
        "  pair | forget-nodes | node identify|reboot|forget|ota|info   (room node, after its next report)\n"
        "  ota [off]   (allow firmware/file uploads from the web page for 10 min)\n"
        "  update [/fw/base_cyd.bin]   (flash the base from a file on the SD card, then restart)\n"
        "  window resume   (end an open-window heating pause now)\n"
        "  led on|off | led <bright 1-255> [period ms] [pulse ms] [idle 0/1] [night-dim 0/1] | led test <r> <g> <b> [s]\n"
        "  power eco 0|1 | power tx <dBm 2-19.5>   (CPU 80 MHz with the screen off; Wi-Fi power)\n"
        "  return YYYY-MM-DD HH:MM [lead h] | return off   (planned return: VIA until it is time to warm up)\n"
        "  net | net on|off | net host <name or address> [port]   (remote access; the rest on the web page, RETE)\n"
        "  touch on|off | cal <xmin> <xmax> <ymin> <ymax> <swap> <invx> <invy>\n"
        "  screen <timeout_s> [max 10-255] [min 1-255] [auto 0/1]\n"
        "  reset-learning duty|offset|profile|all | save | reboot | factory YES\n"
        "  ls [dir] | cat <file> [offset]   (SD card; cat prints hex lines for tools/bench/pull_sd.py)\n"
        "  put <path> <size>   (write a file to the SD card: use tools/bench/push_sd.py)");
}

void printSchedule(const tmc::WeekSchedule& w) {
    for (int d = 0; d < 7; ++d) {
        Serial.printf("  %s:", kDayNames[d]);
        for (int k = 0; k < w.day[d].n; ++k) {
            const tmc::Slot& s = w.day[d].slot[k];
            Serial.printf(" %02u:%02u=%c", s.start_min / 60, s.start_min % 60,
                          s.period == tmc::Period::Comfort ? 'C' : 'N');
        }
        Serial.println();
    }
}

void netStatus() {
    const net::Shown c = net::shown();
    const net::View v = net::view();
    Serial.printf("net    %s", net::stateName(v.state));
    if (c.enabled)
        Serial.printf("  wifi '%s' %d dBm ch %u  vps %s:%u%s  up %lu s, sent %lu kB, retry %lu s", v.ssid, v.rssi, v.channel, c.host,
                      c.port, c.ready ? "" : " (login or certificate missing)", static_cast<unsigned long>(v.online_s),
                      static_cast<unsigned long>(v.sent_kb), static_cast<unsigned long>(v.retry_s));
    Serial.printf("%s%s\n", v.last_error[0] ? "  last problem: " : "", v.last_error);
}

void status() {
    const Snapshot s = shared::read();
    const tmc::Status& st = s.st;
    const tmc::FusionOut& f = st.fusion;
    Serial.printf("TermoMade base fw %d.%d  uptime %lus  snapshot #%lu\n", TM_FW_MAJOR, TM_FW_MINOR,
                  static_cast<unsigned long>(st.uptime_ms / 1000u), static_cast<unsigned long>(s.seq));
    if (s.time_valid) {
        char b[24];
        const time_t t = static_cast<time_t>(s.unix_time);
        struct tm lt;
        localtime_r(&t, &lt);
        strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &lt);
        Serial.printf("time   %s (%s)\n", b, timeSrcName(s.time_src, false));
    } else {
        Serial.println("time   UNKNOWN (AUTO runs as Comfort; set it with 'time')");
    }
    Serial.printf("mode   %s  period %s%s%s%s  sp %.2f  heating %s\n", tmc::toString(s.mode),
                  st.period == tmc::Period::Comfort ? "Comfort" : "Night", st.preheating ? " +preheat" : "",
                  st.override_active ? " +override" : "", st.boost ? " +BOOST" : "", st.sp,
                  st.heating_enabled ? "enabled" : "DISABLED");
    if (st.boost) Serial.printf("boost  %lu s left\n", static_cast<unsigned long>(st.boost_left_s));
    if (st.arrival) Serial.printf("arrive forced heating, %lu s left\n", static_cast<unsigned long>(st.arrival_left_s));
    Serial.printf("temp   %s %.2f  room %s %.2f rh %.1f  base %s %.2f -> %.2f (offset %+.2f, learned %.1f h%s)%s\n",
                  tmc::toString(f.src), f.t_c, f.room_ok ? "ok" : "--", f.t_room, f.rh_room,
                  f.base_ok ? "ok" : "--", f.t_base_raw, f.t_base_corr, f.offset, f.offset_learned_s / 3600.0,
                  f.offset_ready ? ", in fusion" : "", f.disagree ? "  DISAGREE" : "");
    Serial.printf("pi     u %.4f  P %.4f  I %.4f  D %.4f%s%s  algo %s\n", st.u, st.p, st.i, st.d,
                  st.coast ? "  coast" : "",
                  st.recovering ? (st.recovery == tmc::Recovery::Efficient ? "  recovery-eff" : (st.recovery == tmc::Recovery::Balanced ? "  recovery-bal" : "  recovery-fast")) : "",
                  st.algo_active == tmc::Algo::Classic ? "CLASSIC" : "PULSE");
    Serial.printf("valve  %s (%s)  next %ld s  lockout %lu s  relay %s%s\n", st.valve_open ? "OPEN" : "closed",
                  tmc::toString(st.reason), st.next_action_s == UINT32_MAX ? -1L : static_cast<long>(st.next_action_s),
                  static_cast<unsigned long>(st.lockout_s), s.relay_on ? "ON" : "off", st.limp ? "  LIMP" : "");
    Serial.printf("today  %.1f min open, %lu pulses, open streak %lu s\n", st.billed_today_s / 60.0,
                  static_cast<unsigned long>(st.pulses_today), static_cast<unsigned long>(st.open_streak_s));
    Serial.printf("alarms 0x%02X", st.alarms);
    for (int b = 0; b < 7; ++b)
        if (st.alarms & (1u << b)) Serial.printf(" %s", kAlarmNames[b]);
    Serial.println();
    static const char* hum[] = {"unknown", "ok", "too dry", "too humid", "STEAM (cooking/shower)"};
    const int hi = static_cast<int>(st.humidity);
    Serial.printf("air    %s, dew point %.1f\n", hi >= 0 && hi <= 4 ? hum[hi] : "?", st.dew_point_c);
    Serial.printf("learn  day profile %d/48 half hours%s%s%s\n", st.profile_slots, st.held ? "  HELD reading" : "",
                  st.limp_profile ? "  LIMP from profile" : "", st.window_open ? "  WINDOW pause" : "");
    if (st.window_open) Serial.printf("window open-window pause, %lu s left ('window resume' ends it)\n", static_cast<unsigned long>(st.window_left_s));
    if (s.node_paired)
        Serial.printf("node   paired, last frame %ld s ago, RSSI %d dBm\n",
                      s.node_age_s == UINT32_MAX ? -1L : static_cast<long>(s.node_age_s), s.node_rssi);
    else
        Serial.println("node   NOT paired ('pair' then power the node, or hold its BOOT 3 s)");
    if (s.node.valid) {
        const radio_base::NodeInfo& n = s.node;
        Serial.printf("node   fw %u.%u boot %lu up %u min, sensor %s (errors: %u in a row, %u total), rtc %s, battery ",
                      n.fw_major, n.fw_minor, static_cast<unsigned long>(n.boot), n.uptime_min,
                      n.sensor_error ? "ERROR" : "ok", n.err_streak, n.err_total, n.has_rtc ? "yes" : "no");
        if (n.battery_mv) Serial.printf("%u mV %d %%%s\n", n.battery_mv, n.battery_pct, n.low_battery ? " LOW" : "");
        else Serial.println("none (USB)");
    }
    Serial.printf("light  %d %% (raw %u, live %u, range %u bright .. %u dark)  screen %u s, bright %u..%u %s\n",
                  s.light_pct, s.light_raw, light::rawLive(), light::rangeBright(), light::rangeDark(),
                  s.cfg.screen_timeout_s, s.cfg.brightness_min, s.cfg.brightness, s.cfg.auto_brightness ? "auto" : "fixed");
    Serial.printf("misc   ds18b20 %s  sd %s  pairing %s  dropped: req %lu log %lu  heap %lu  reset %s\n",
                  s.ds18b20_present ? "ok" : "MISSING", s.sd_ok ? "ok" : "no", s.pairing_open ? "OPEN" : "closed",
                  static_cast<unsigned long>(s.req_dropped), static_cast<unsigned long>(logger::dropped()),
                  static_cast<unsigned long>(ESP.getFreeHeap()), s.reset_reason);
    Serial.printf("power  chip %.1f C, CPU %u MHz (eco %s), Wi-Fi %.1f dBm, LED %s (%s, bright %u)%s\n",
                  static_cast<double>(s.chip_c), s.cpu_mhz, s.cfg.eco_cpu ? "on" : "off", s.cfg.wifi_tx_qdbm / 4.0,
                  led::stateName(), s.cfg.led.enabled ? "on" : "off", s.cfg.led.bright,
                  fw_update::pendingVerify() ? "  FIRMWARE ON TRIAL (confirmed after 2 min)" : "");
    Serial.printf("heap   free %lu, lowest %lu, largest block %lu\n", static_cast<unsigned long>(ESP.getFreeHeap()),
                  static_cast<unsigned long>(ESP.getMinFreeHeap()), static_cast<unsigned long>(ESP.getMaxAllocHeap()));
    if (s.ret.at) {
        char b[24];
        const time_t t = static_cast<time_t>(s.ret.at);
        struct tm lt;
        localtime_r(&t, &lt);
        strftime(b, sizeof b, "%Y-%m-%d %H:%M", &lt);
        Serial.printf("return %s, heating %s\n", b, s.ret.started ? "ON for it" : "starts in time");
    }
    netStatus();
    const SimView& v = s.sim;
    if (v.active)
        Serial.printf("SIM    %.1f h, ambient %s, air %.2f sensor %.2f mass %.2f return %.1f out %.1f C, %.0f W, "
                      "valve %s, open %lu min, %.2f kWh, real room %s%.2f\n",
                      v.elapsed_s / 3600.0, v.fallback ? "REAL->synthetic (node silent)" : (v.ambient == SimAmbient::Real ? "real" : "synthetic"),
                      static_cast<double>(v.air_c), static_cast<double>(v.sensor_c), static_cast<double>(v.mass_c),
                      static_cast<double>(v.return_c), static_cast<double>(v.out_c), static_cast<double>(v.power_w),
                      v.valve_open ? "OPEN" : "closed", static_cast<unsigned long>(v.open_s / 60u),
                      static_cast<double>(v.heat_kwh), v.real_ok ? "" : "(stale) ", static_cast<double>(v.real_c));
}

void printParam(const tmc::ControlParams& p, int i) {
    const double v = getParam(p, i);
    if (kParams[i].type == PType::F64) Serial.printf("  %-28s %.4g %s\n", kParams[i].name, v, kParams[i].unit);
    else Serial.printf("  %-28s %.0f %s\n", kParams[i].name, v, kParams[i].unit);
}

// "2026-12-28" "18:30[:05]" (local time) -> unix, 0 = invalid
uint32_t parseLocal(const char* date, const char* clock) {
    int Y = 0, M = 0, D = 0, h = 0, m = 0, sec = 0;
    if (!date || !clock || sscanf(date, "%d-%d-%d", &Y, &M, &D) != 3 ||
        sscanf(clock, "%d:%d:%d", &h, &m, &sec) < 2 || Y < 2025 || Y > 2099 || M < 1 || M > 12 || D < 1 ||
        D > 31 || h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 59)
        return 0;
    struct tm lt = {};
    lt.tm_year = Y - 1900;
    lt.tm_mon = M - 1;
    lt.tm_mday = D;
    lt.tm_hour = h;
    lt.tm_min = m;
    lt.tm_sec = sec;
    lt.tm_isdst = -1;   // let the TZ rules decide (CET / CEST)
    const time_t t = mktime(&lt);
    return t > 0 && lt.tm_mday == D ? static_cast<uint32_t>(t) : 0;
}

bool parseMode(const char* s, tmc::Mode* m) {
    if (!s) return false;
    if (!strcmp(s, "auto")) *m = tmc::Mode::Auto;
    else if (!strcmp(s, "comfort") || !strcmp(s, "giorno")) *m = tmc::Mode::Comfort;
    else if (!strcmp(s, "night") || !strcmp(s, "notte")) *m = tmc::Mode::Night;
    else if (!strcmp(s, "away") || !strcmp(s, "via")) *m = tmc::Mode::Away;
    else if (!strcmp(s, "off") || !strcmp(s, "spento")) *m = tmc::Mode::Off;
    else return false;
    return true;
}

// "all" "wk" (Mon-Fri) "we" (Sat-Sun) or a day name -> bit mask (bit 0 = Monday)
uint8_t parseDays(const char* s) {
    if (!s) return 0;
    if (!strcmp(s, "all")) return 0x7F;
    if (!strcmp(s, "wk")) return 0x1F;
    if (!strcmp(s, "we")) return 0x60;
    for (int d = 0; d < 7; ++d)
        if (!strcmp(s, kDayNames[d])) return static_cast<uint8_t>(1u << d);
    return 0;
}

void cmdSched(char* save) {
    const char* a = strtok_r(nullptr, " ", &save);
    const Snapshot snap = shared::read();
    if (snap.seq == 0) { Serial.println("ERR not ready, try again"); return; }
    tmc::WeekSchedule w = snap.cfg.schedule;
    if (!a) {
        printSchedule(w);
        return;
    }
    if (!strcmp(a, "default")) {
        shared::postSchedule(tmc::WeekSchedule::makeDefault());
        Serial.println("OK default schedule (Comfort 06:30-22:30 every day)");
        return;
    }
    const uint8_t mask = parseDays(a);
    if (!mask) { Serial.println("ERR days: all|wk|we|mon..sun"); return; }
    tmc::DaySchedule ds;
    for (const char* t = strtok_r(nullptr, " ", &save); t; t = strtok_r(nullptr, " ", &save)) {
        unsigned hh = 99, mm = 99;
        char c = 0;
        if (sscanf(t, "%u:%u=%c", &hh, &mm, &c) != 3 || hh > 23 || mm > 59 || (c != 'C' && c != 'N' && c != 'c' && c != 'n')) {
            Serial.printf("ERR bad slot '%s' (use HH:MM=C or HH:MM=N)\n", t);
            return;
        }
        if (ds.n >= tmc::DaySchedule::kMaxSlots) { Serial.println("ERR max 4 slots per day"); return; }
        ds.slot[ds.n].start_min = static_cast<uint16_t>(hh * 60 + mm);
        ds.slot[ds.n].period = (c == 'C' || c == 'c') ? tmc::Period::Comfort : tmc::Period::Night;
        ++ds.n;
    }
    if (ds.n == 0) { Serial.println("ERR give at least one slot"); return; }
    for (int d = 0; d < 7; ++d)
        if (mask & (1u << d)) w.day[d] = ds;
    w.sanitize();
    shared::postSchedule(w);
    Serial.println("OK new schedule:");
    printSchedule(w);
}

void cmdTime(char* save) {
    const char* date = strtok_r(nullptr, " ", &save);
    const char* clock = strtok_r(nullptr, " ", &save);
    const uint32_t t = parseLocal(date, clock);
    if (!t) { Serial.println("ERR usage: time YYYY-MM-DD HH:MM[:SS]  (local time)"); return; }
    post(ReqType::SetTime, 0, 0.0, static_cast<uint32_t>(t));
    Serial.printf("OK time set request: unix %lu\n", static_cast<unsigned long>(t));
}

void execute(char* line) {
    char* save = nullptr;
    const char* cmd = strtok_r(line, " ", &save);
    if (!cmd) return;
    const char* a1 = nullptr;
    const char* a2 = nullptr;
    auto args = [&]() { a1 = strtok_r(nullptr, " ", &save); a2 = strtok_r(nullptr, " ", &save); };

    if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) { help(); return; }
    if (!strcmp(cmd, "status") || !strcmp(cmd, "s")) { status(); return; }
    if (!strcmp(cmd, "ldr")) { light::diag(); return; }
    if (!strcmp(cmd, "return")) {
        args();
        const char* a3 = strtok_r(nullptr, " ", &save);
        long lead = 0;
        if (a1 && !strcmp(a1, "off")) { post(ReqType::CancelReturn); Serial.println("OK"); return; }
        const uint32_t t = parseLocal(a1, a2);
        if (!t || (a3 && (!parseLong(a3, &lead) || lead < 1 || lead > 48))) {
            Serial.println("ERR usage: return YYYY-MM-DD HH:MM [lead 1-48 h] | return off");
            return;
        }
        post(ReqType::SetReturn, static_cast<int32_t>(lead), 1.0, t);
        Serial.println("OK VIA until it is time to warm up (see 'status')");
        return;
    }
    if (!strcmp(cmd, "net")) {
        args();
        const char* a3 = strtok_r(nullptr, " ", &save);
        long port = 8883;
        char msg[80] = "OK";
        if (a1 && (!strcmp(a1, "on") || !strcmp(a1, "off"))) {
            if (!net::setEnabled(!strcmp(a1, "on"))) strcpy(msg, "ERR not saved");
        } else if (a1 && !strcmp(a1, "host") && a2 && (!a3 || (parseLong(a3, &port) && port > 0 && port < 65536))) {
            net::setHost(a2, static_cast<uint16_t>(port), msg, sizeof msg);
        } else if (a1) {
            strcpy(msg, "ERR usage: net | net on|off | net host <name or address> [port]");
        } else {
            netStatus();
            return;
        }
        Serial.println(msg);
        return;
    }
    if (!strcmp(cmd, "ls")) {
        args();
        logger::list(a1 ? a1 : "/log");
        return;
    }
    if (!strcmp(cmd, "cat")) {
        args();
        long from = 0;
        if (!a1) { Serial.println("ERR cat <file> [offset]"); return; }
        if (a2 && (!parseLong(a2, &from) || from < 0)) { Serial.println("ERR offset"); return; }
        logger::dump(a1, static_cast<uint32_t>(from));
        return;
    }
    if (!strcmp(cmd, "P")) {   // put chunk (machine protocol, no help text)
        args();
        const char* a3 = strtok_r(nullptr, " ", &save);
        long off = 0;
        if (!parseLong(a1, &off) || !a2 || !a3) { Serial.println("ERR P <offset> <hex> <crc32>"); return; }
        logger::putChunk(static_cast<uint32_t>(off), a2, static_cast<uint32_t>(strtoul(a3, nullptr, 16)));
        return;
    }
    if (!strcmp(cmd, "put")) {
        args();
        long size = 0;
        if (!a1 || !parseLong(a2, &size) || size <= 0) { Serial.println("ERR put <path> <size>  (use tools/bench/push_sd.py)"); return; }
        logger::putBegin(a1, static_cast<uint32_t>(size));
        return;
    }
    if (!strcmp(cmd, "putend")) {
        args();
        if (!a1) { Serial.println("ERR putend <crc32>"); return; }
        logger::putEnd(static_cast<uint32_t>(strtoul(a1, nullptr, 16)));
        return;
    }
    if (!strcmp(cmd, "sim")) {
        args();
        const char* a3 = strtok_r(nullptr, " ", &save);
        double v = NAN;
        if (a1 && !strcmp(a1, "start") && a2 && (!strcmp(a2, "real") || !strcmp(a2, "synth"))) {
            if (a3 && !parseDouble(a3, &v)) { Serial.println("ERR start temperature"); return; }
            post(ReqType::Sim, static_cast<int32_t>(!strcmp(a2, "real") ? SimCmd::StartReal : SimCmd::StartSynthetic), v);
        } else if (a1 && !strcmp(a1, "stop")) {
            post(ReqType::Sim, static_cast<int32_t>(SimCmd::Stop));
        } else if (a1 && (!strcmp(a1, "real") || !strcmp(a1, "synth"))) {
            post(ReqType::Sim, static_cast<int32_t>(!strcmp(a1, "real") ? SimCmd::AmbientReal : SimCmd::AmbientSynthetic));
        } else if (a1 && !strcmp(a1, "offset") && parseDouble(a2, &v)) {
            post(ReqType::Sim, static_cast<int32_t>(SimCmd::Offset), v);
        } else {
            Serial.println("ERR usage: sim start real|synth [start C] | stop | real | synth | offset <K>");
            return;
        }
        Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "params")) {
        const tmc::ControlParams p = shared::read().cfg.params;
        for (int i = 0; i < kParamCount; ++i) printParam(p, i);
        return;
    }
    if (!strcmp(cmd, "get")) {
        args();
        const int i = a1 ? findParam(a1) : -1;
        if (i < 0) { Serial.println("ERR unknown parameter (see 'params')"); return; }
        printParam(shared::read().cfg.params, i);
        return;
    }
    if (!strcmp(cmd, "set")) {
        args();
        const int i = a1 ? findParam(a1) : -1;
        double v = 0;
        if (i < 0 || !parseDouble(a2, &v)) { Serial.println("ERR usage: set <name> <value> (see 'params')"); return; }
        post(ReqType::SetParam, i, v);
        Serial.println("OK (out-of-range values are clamped; check with 'get')");
        return;
    }
    if (!strcmp(cmd, "mode")) {
        args();
        tmc::Mode m;
        if (!parseMode(a1, &m)) { Serial.println("ERR usage: mode auto|comfort|night|away|off"); return; }
        post(ReqType::SetMode, static_cast<int32_t>(m));
        Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "sp")) {
        args();
        double v = 0;
        if (!parseDouble(a1, &v)) { Serial.println("ERR usage: sp <degC> (5..25)"); return; }
        post(ReqType::SetSetpoint, 0, v);
        Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "boost")) {
        args();
        long mins = 0;
        if (a1 && !strcmp(a1, "off")) { post(ReqType::StopBoost); Serial.println("OK"); return; }
        if (!parseLong(a1, &mins) || mins < 1 || mins > 240) { Serial.println("ERR usage: boost <1..240 min>|off"); return; }
        post(ReqType::StartBoost, static_cast<int32_t>(mins));
        Serial.println("OK (boost never shortens the 5 min valve pause)");
        return;
    }
    if (!strcmp(cmd, "arrive") || !strcmp(cmd, "arrivo")) {
        post(ReqType::Arrive);
        Serial.println("OK ARRIVO: AUTO + forced heating (ends early within arrival_stop_c of the setpoint)");
        return;
    }
    if (!strcmp(cmd, "limp")) {
        args();
        long pct = 0;
        if (a1 && !strcmp(a1, "auto")) { post(ReqType::SetLimpLevel, 0, -1.0); Serial.println("OK automatic"); return; }
        if (!parseLong(a1, &pct) || pct < 0 || pct > 30) { Serial.println("ERR usage: limp auto|<0..30 %>"); return; }
        post(ReqType::SetLimpLevel, 0, pct / 100.0);
        Serial.println("OK (only used while no temperature is valid; capped at limp_max; forgotten at reboot)");
        return;
    }
    if (!strcmp(cmd, "time")) { cmdTime(save); return; }
    if (!strcmp(cmd, "sched")) { cmdSched(save); return; }
    if (!strcmp(cmd, "pair")) { radio_base::openPairing(); Serial.println("OK pairing open for 60 s"); return; }
    if (!strcmp(cmd, "forget-nodes")) { radio_base::forgetAll(); Serial.println("OK all nodes forgotten"); return; }
    if (!strcmp(cmd, "node")) {
        args();
        uint8_t c = 0;
        if (a1 && !strcmp(a1, "identify")) c = tmp::kCmdIdentify;
        else if (a1 && !strcmp(a1, "reboot")) c = tmp::kCmdReboot;
        else if (a1 && !strcmp(a1, "forget")) c = tmp::kCmdForget;
        else if (a1 && !strcmp(a1, "ota")) {
            c = tmp::kCmdOta;
            web::allowUpdate(10);   // the node downloads /fw/<image>.bin from us
            Serial.println("NOTE the node fetches /fw/<image>.bin from the SD card (e.g. /fw/heltec8_sht31.bin)");
        } else if (a1 && !strcmp(a1, "info")) { status(); return; }
        if (!c) { Serial.println("ERR usage: node identify|reboot|forget|ota|info"); return; }
        Serial.println(radio_base::sendCommand(c) ? "OK sent after the node's next report (<= 30 s)" : "ERR no room node paired");
        return;
    }
    if (!strcmp(cmd, "ota")) {
        args();
        const bool off = a1 && !strcmp(a1, "off");
        web::allowUpdate(off ? 0 : 10);
        Serial.println(off ? "OK firmware upload disabled" : "OK firmware upload allowed for 10 min (web page)");
        return;
    }
    if (!strcmp(cmd, "update")) {
        args();
        char msg[80];
        const bool ok = fw_update::startFromSd(a1 ? a1 : "/fw/base_cyd.bin", msg, sizeof msg);
        Serial.printf("%s %s\n", ok ? "OK" : "ERR", msg);
        return;
    }
    if (!strcmp(cmd, "window")) {
        args();
        if (!a1 || strcmp(a1, "resume") != 0) { Serial.println("ERR usage: window resume"); return; }
        post(ReqType::ResumeWindow);
        Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "led")) {
        Request r;
        r.type = ReqType::SetLed;
        for (auto& x : r.v) x = -1;
        const char* t[5] = {};
        for (auto& x : t) x = strtok_r(nullptr, " ", &save);
        long v[5] = {-1, -1, -1, -1, -1};
        if (t[0] && !strcmp(t[0], "test")) {
            long rgb[4] = {0, 0, 0, 5};
            for (int k = 0; k < 4; ++k)
                if (t[k + 1] && (!parseLong(t[k + 1], &rgb[k]) || rgb[k] < 0 || rgb[k] > 255)) { Serial.println("ERR led test <r> <g> <b> [s]"); return; }
            led::test(static_cast<uint8_t>(rgb[0]), static_cast<uint8_t>(rgb[1]), static_cast<uint8_t>(rgb[2]), static_cast<uint32_t>(rgb[3]) * 1000u);
            Serial.println("OK");
            return;
        }
        if (t[0] && (!strcmp(t[0], "on") || !strcmp(t[0], "off"))) {
            r.v[0] = !strcmp(t[0], "on") ? 1 : 0;
        } else {
            for (int k = 0; k < 5; ++k)
                if (t[k] && !parseLong(t[k], &v[k])) { Serial.println("ERR usage: led on|off | led <bright> [period] [pulse] [idle] [dim]"); return; }
            if (v[0] < 1 || v[0] > 255) { Serial.println("ERR bright 1..255"); return; }
            r.v[0] = 1;
            for (int k = 0; k < 5; ++k) r.v[k + 1] = static_cast<int16_t>(v[k]);
        }
        Serial.println(shared::postRequest(r) ? "OK" : "ERR request queue full");
        return;
    }
    if (!strcmp(cmd, "power")) {
        args();
        Request r;
        r.type = ReqType::SetPower;
        for (auto& x : r.v) x = -1;
        double d = 0;
        if (a1 && !strcmp(a1, "eco") && a2 && (!strcmp(a2, "0") || !strcmp(a2, "1"))) r.v[0] = a2[0] == '1' ? 1 : 0;
        else if (a1 && !strcmp(a1, "tx") && parseDouble(a2, &d) && d >= 2.0 && d <= 19.5) r.v[1] = static_cast<int16_t>(d * 4.0 + 0.5);
        else { Serial.println("ERR usage: power eco 0|1 | power tx <dBm 2-19.5>"); return; }
        Serial.println(shared::postRequest(r) ? "OK" : "ERR request queue full");
        return;
    }
    if (!strcmp(cmd, "touch")) {
        args();
        const bool on = a1 && !strcmp(a1, "on");
        ui::setRawTouchDump(on);
        Serial.printf("OK raw touch dump %s\n", on ? "on (touch the corners)" : "off");
        return;
    }
    if (!strcmp(cmd, "cal")) {
        Request r;
        r.type = ReqType::SetTouchCal;
        for (int k = 0; k < 7; ++k) {
            long v = 0;
            if (!parseLong(strtok_r(nullptr, " ", &save), &v) || v < 0 || v > 4095) {
                Serial.println("ERR usage: cal <xmin> <xmax> <ymin> <ymax> <swap 0/1> <invx 0/1> <invy 0/1>");
                return;
            }
            r.v[k] = static_cast<int16_t>(v);
        }
        if (!shared::postRequest(r)) Serial.println("ERR request queue full");
        else Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "screen")) {
        args();
        const char* a3 = strtok_r(nullptr, " ", &save);
        const char* a4 = strtok_r(nullptr, " ", &save);
        long to = 0, mx = -1, mn = -1, au = -1;
        if (!parseLong(a1, &to) || to < 10 || to > 255 || (a2 && (!parseLong(a2, &mx) || mx < 10 || mx > 255)) ||
            (a3 && (!parseLong(a3, &mn) || mn < 1 || mn > 255)) || (a4 && (!parseLong(a4, &au) || au < 0 || au > 1))) {
            Serial.println("ERR usage: screen <timeout 10-255 s> [max 10-255] [min 1-255] [auto 0/1]");
            return;
        }
        Request r;
        r.type = ReqType::SetScreen;
        r.i = static_cast<int32_t>(to);
        r.v[0] = static_cast<int16_t>(mx);
        r.v[1] = static_cast<int16_t>(mn);
        r.v[2] = static_cast<int16_t>(au);
        if (shared::postRequest(r)) Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "reset-learning")) {
        args();
        int32_t bits = 0;
        if (a1 && !strcmp(a1, "duty")) bits = 1;
        else if (a1 && !strcmp(a1, "offset")) bits = 2;
        else if (a1 && !strcmp(a1, "profile")) bits = 4;
        else if (a1 && !strcmp(a1, "all")) bits = 7;
        if (!bits) { Serial.println("ERR usage: reset-learning duty|offset|profile|all"); return; }
        post(ReqType::ResetLearning, bits);
        Serial.println("OK");
        return;
    }
    if (!strcmp(cmd, "save")) { post(ReqType::SaveNow); Serial.println("OK"); return; }
    if (!strcmp(cmd, "reboot")) { post(ReqType::Reboot); Serial.println("OK rebooting (valve closes, 5 min lockout)"); return; }
    if (!strcmp(cmd, "factory")) {
        args();
        if (!a1 || strcmp(a1, "YES") != 0) { Serial.println("ERR type 'factory YES' to erase all settings and nodes"); return; }
        post(ReqType::FactoryReset);
        Serial.println("OK erasing and rebooting");
        return;
    }
    Serial.printf("ERR unknown command '%s' (help)\n", cmd);
}

}  // namespace

namespace cli {

void loop() {
    while (Serial.available() > 0) {
        const int c = Serial.read();
        if (c < 0) break;
        if (c == '\r') continue;
        if (c == '\n') {
            g_line[g_len] = 0;
            if (g_overflow) Serial.println("ERR line too long");
            else execute(g_line);
            g_len = 0;
            g_overflow = false;
            continue;
        }
        if (g_len + 1 < sizeof g_line) g_line[g_len++] = static_cast<char>(c);
        else g_overflow = true;
    }
}

}  // namespace cli
