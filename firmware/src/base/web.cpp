#include "web.h"
#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <SD.h>
#include <Update.h>
#include <WiFi.h>
#include <atomic>
#include <cmath>
#include "base_config.h"
#include "fw_update.h"
#include "history.h"
#include "led.h"
#include "logger.h"
#include "net.h"
#include "param_table.h"
#include "radio_base.h"
#include "shared.h"
#include "status_text.h"
#include "tm_protocol.h"
#include "tm_util.h"
#include "web_page.h"

namespace {
AsyncWebServer g_srv(80);
bool g_ota_ok = false;
bool g_ota_denied = false;
std::atomic<uint32_t> g_ota_until_ms{0};
std::atomic<bool> g_ota_window{false};
// file upload to the SD card (/api/upload): one at a time, only inside the update window
File g_up_file;
bool g_up_ok = false;
bool g_up_denied = false;
char g_up_msg[96] = "";

// request argument from the form body or the query string; nullptr if absent
const char* arg(AsyncWebServerRequest* rq, const char* name) {
    if (rq->hasParam(name, true)) return rq->getParam(name, true)->value().c_str();
    if (rq->hasParam(name)) return rq->getParam(name)->value().c_str();
    return nullptr;
}

bool num(const char* s, double* out) {
    if (!s || !*s) return false;
    char* end = nullptr;
    const double v = strtod(s, &end);
    if (end == s || *end != 0 || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

void reply(AsyncWebServerRequest* rq, bool ok, const char* msg) {
    char b[96];
    snprintf(b, sizeof b, "{\"ok\":%s,\"msg\":\"%s\"}", ok ? "true" : "false", msg);
    rq->send(ok ? 200 : 400, "application/json", b);
}

bool post(ReqType t, int32_t i = 0, double d = 0.0, uint32_t u = 0) {
    Request r;
    r.type = t;
    r.i = i;
    r.d = d;
    r.u = u;
    return shared::postRequest(r, 0);   // async_tcp task: never wait for the queue
}

int16_t sat16(double x, double lo, double hi) { return static_cast<int16_t>(x < lo ? lo : (x > hi ? hi : x)); }

// JSON number, or null for NaN/inf (printf would write "nan", which is not JSON)
void jnum(AsyncResponseStream* o, const char* key, double v, int dec, bool valid = true) {
    if (valid && std::isfinite(v)) o->printf("\"%s\":%.*f,", key, dec, v);
    else o->printf("\"%s\":null,", key);
}

// JSON string value: the texts are ours (no quotes / backslashes), but be safe anyway
void jstr(AsyncResponseStream* o, const char* key, const char* v) {
    o->printf("\"%s\":\"", key);
    for (const char* c = v; *c; ++c) {
        if (*c == '"' || *c == '\\') o->print('\\');
        if (static_cast<unsigned char>(*c) >= 0x20) o->print(*c);
    }
    o->print("\",");
}

void handleStatus(AsyncWebServerRequest* rq) {
    const Snapshot s = shared::read();
    if (s.seq == 0) {   // starting, or the snapshot lock timed out: no made-up values
        rq->send(503, "application/json", "{\"ok\":false,\"msg\":\"starting\"}");
        return;
    }
    const tmc::Status& st = s.st;
    const tmc::FusionOut& f = st.fusion;
    AsyncResponseStream* o = rq->beginResponseStream("application/json");
    o->addHeader("Cache-Control", "no-store");
    o->print("{");
    jnum(o, "t", f.t_c, 2, f.src != tmc::TempSource::None);
    jnum(o, "t_room", f.t_room, 2, f.room_ok);
    jnum(o, "rh", f.rh_room, 1, f.rh_room >= 0);
    jnum(o, "t_base", f.t_base_corr, 2, f.base_ok);
    jnum(o, "offset", f.offset, 2);
    jnum(o, "sp", st.sp, 2);
    jnum(o, "u", st.u, 3);
    jnum(o, "p", st.p, 3);
    jnum(o, "i", st.i, 3);
    jnum(o, "dew", st.dew_point_c, 1, f.rh_room >= 0);
    o->printf("\"src\":\"%s\",\"mode\":%d,\"period\":%d,\"heating\":%s,\"valve\":%s,\"reason\":\"%s\",",
              tmc::toString(f.src), static_cast<int>(s.mode), static_cast<int>(st.period),
              st.heating_enabled ? "true" : "false", st.valve_open ? "true" : "false", tmc::toString(st.reason));
    o->printf("\"next_s\":%ld,\"lock_s\":%lu,\"boost\":%s,\"boost_left_s\":%lu,\"arrival\":%s,\"arrival_left_s\":%lu,",
              st.next_action_s == UINT32_MAX ? -1L : static_cast<long>(st.next_action_s),
              static_cast<unsigned long>(st.lockout_s), st.boost ? "true" : "false",
              static_cast<unsigned long>(st.boost_left_s), st.arrival ? "true" : "false",
              static_cast<unsigned long>(st.arrival_left_s));
    o->printf("\"preheat\":%s,\"override\":%s,\"waiting\":%s,\"limp\":%s,\"limp_level\":%.2f,\"limp_max\":%.2f,"
              "\"alarms\":%u,\"humidity\":%d,",
              st.preheating ? "true" : "false", st.override_active ? "true" : "false",
              st.waiting_sensors ? "true" : "false", st.limp ? "true" : "false", st.limp_level,
              s.cfg.params.limp_max, st.alarms, static_cast<int>(st.humidity));
    o->printf("\"time_valid\":%s,\"unix\":%lu,\"hh\":%u,\"mm\":%u,\"billed_s\":%lu,\"pulses\":%lu,",
              s.time_valid ? "true" : "false", static_cast<unsigned long>(s.unix_time), s.hour, s.minute,
              static_cast<unsigned long>(st.billed_today_s), static_cast<unsigned long>(st.pulses_today));
    o->printf("\"node\":%s,\"node_age_s\":%ld,\"rssi\":%d,\"light\":%d,\"sd\":%s,\"relay\":%s,",
              s.node_paired ? "true" : "false", s.node_age_s == UINT32_MAX ? -1L : static_cast<long>(s.node_age_s),
              s.node_rssi, s.light_pct, s.sd_ok ? "true" : "false", s.relay_on ? "true" : "false");
    // simple schedule view: first Comfort / following Night start of Monday
    int day = -1, night = -1;
    const tmc::DaySchedule& d0 = s.cfg.schedule.day[0];
    for (int k = 0; k < d0.n; ++k)
        if (d0.slot[k].period == tmc::Period::Comfort && day < 0) day = d0.slot[k].start_min;
    for (int k = 0; k < d0.n; ++k)
        if (d0.slot[k].period == tmc::Period::Night && d0.slot[k].start_min > day && night < 0) night = d0.slot[k].start_min;
    o->printf("\"sched_day\":%d,\"sched_night\":%d,\"scr_timeout\":%u,\"scr_max\":%u,\"scr_min\":%u,\"scr_auto\":%u,",
              day, night, s.cfg.screen_timeout_s, s.cfg.brightness, s.cfg.brightness_min, s.cfg.auto_brightness);
    {   // heating profile: 0 eco, 1 balanced, 2 performance, -1 mixed
        o->printf("\"profile\":%d,", profileOf(s.cfg.params));
    }
    o->printf("\"pairing\":%s,", s.pairing_open ? "true" : "false");
    o->printf("\"ota_left_s\":%lu,", static_cast<unsigned long>(web::updateWindowLeftS()));
    {   // the same two Italian lines as the touch screen (status_text.h)
        TextLine line;
        statusLine(s, &line);
        jstr(o, "status_txt", line.txt);
        jstr(o, "status_tone", toneName(line.tone));
        infoLine(s, &line);
        jstr(o, "info_txt", line.txt);
        jstr(o, "info_tone", toneName(line.tone));
    }
    o->printf("\"ret_at\":%lu,\"ret_on\":%s,\"ret_lead\":%u,\"net\":\"%s\",", static_cast<unsigned long>(s.ret.at),
              s.ret.started ? "true" : "false", s.ret.lead_h, net::stateName(net::view().state));
    o->printf("\"held\":%s,\"window\":%s,\"window_left_s\":%lu,\"limp_profile\":%s,\"profile_slots\":%d,",
              st.held ? "true" : "false", st.window_open ? "true" : "false", static_cast<unsigned long>(st.window_left_s),
              st.limp_profile ? "true" : "false", st.profile_slots);
    if (s.node.valid) {
        const radio_base::NodeInfo& n = s.node;
        o->printf("\"node_info\":{\"fw\":\"%u.%u\",", n.fw_major, n.fw_minor);
        if (n.battery_mv) o->printf("\"bat_mv\":%u,", n.battery_mv);
        else o->print("\"bat_mv\":null,");
        if (n.battery_pct >= 0) o->printf("\"bat_pct\":%d,", n.battery_pct);
        else o->print("\"bat_pct\":null,");
        o->printf("\"low_bat\":%s,\"sensor_err\":%s,\"err_streak\":%u,\"err_total\":%u,\"rtc\":%s,\"boot\":%lu,\"uptime_min\":%u},",
                  n.low_battery ? "true" : "false", n.sensor_error ? "true" : "false", n.err_streak, n.err_total,
                  n.has_rtc ? "true" : "false", static_cast<unsigned long>(n.boot), n.uptime_min);
    } else {
        o->print("\"node_info\":null,");
    }
    const LedCfg& l = s.cfg.led;
    o->printf("\"led\":{\"en\":%u,\"br\":%u,\"per\":%u,\"pul\":%u,\"idle\":%u,\"dim\":%u,\"state\":\"%s\"},",
              l.enabled, l.bright, l.period_ms, l.pulse_ms, l.idle, l.night_dim, led::stateName());
    o->printf("\"chip_c\":%.1f,\"cpu_mhz\":%u,\"eco_cpu\":%u,\"tx_dbm\":%.2f,\"fw_sd_busy\":%s,\"fw_trial\":%s,",
              static_cast<double>(s.chip_c), s.cpu_mhz, s.cfg.eco_cpu, s.cfg.wifi_tx_qdbm / 4.0,
              fw_update::busy() ? "true" : "false", fw_update::pendingVerify() ? "true" : "false");
    if (s.sim.active)   // bench simulation (sim.h): the temperatures above are the model's
        o->printf("\"sim\":{\"ambient\":%u,\"out\":%.1f,\"air\":%.2f,\"ret\":%.1f,\"power_w\":%.0f,\"open_s\":%lu,\"kwh\":%.2f,\"h\":%.2f},",
                  s.sim.fallback ? 2u : static_cast<unsigned>(s.sim.ambient), static_cast<double>(s.sim.out_c),
                  static_cast<double>(s.sim.air_c), static_cast<double>(s.sim.return_c), static_cast<double>(s.sim.power_w),
                  static_cast<unsigned long>(s.sim.open_s), static_cast<double>(s.sim.heat_kwh), s.sim.elapsed_s / 3600.0);
    else o->printf("\"sim\":null,");
    o->printf("\"fw\":\"%d.%d\",\"uptime_s\":%lu,\"reset\":\"%s\"}", TM_FW_MAJOR, TM_FW_MINOR,
              static_cast<unsigned long>(st.uptime_ms / 1000u), s.reset_reason);
    rq->send(o);
}

// GET /api/history?h=6 : last h hours (1..48), oldest first, <= 240 points.
// {"step_s":120,"now":unix|0,"t":[..|null],"sp":[..|null],"v":[0..100]}
void handleHistory(AsyncWebServerRequest* rq) {
    static history::Point pts[240];   // only the async_tcp task serves requests
    double h = 6;
    num(arg(rq, "h"), &h);
    if (!(h >= 1)) h = 1;
    if (h > 48) h = 48;
    uint32_t step_s = 0;
    const int n = history::read(static_cast<uint32_t>(h * 3600.0), pts, 240, &step_s);
    const Snapshot s = shared::read();
    AsyncResponseStream* o = rq->beginResponseStream("application/json");
    o->addHeader("Cache-Control", "no-store");
    o->printf("{\"step_s\":%lu,\"now\":%lu,\"t\":[", static_cast<unsigned long>(step_s),
              static_cast<unsigned long>(s.time_valid ? s.unix_time : 0));
    for (int i = 0; i < n; ++i) {
        if (pts[i].has_t) o->printf("%s%.2f", i ? "," : "", pts[i].t_c);
        else o->print(i ? ",null" : "null");
    }
    o->print("],\"sp\":[");
    for (int i = 0; i < n; ++i) {
        if (pts[i].has_sp) o->printf("%s%.1f", i ? "," : "", pts[i].sp_c);
        else o->print(i ? ",null" : "null");
    }
    o->print("],\"v\":[");
    for (int i = 0; i < n; ++i) o->printf("%s%u", i ? "," : "", pts[i].valve_pct);
    o->print("]}");
    rq->send(o);
}

void handleParams(AsyncWebServerRequest* rq) {
    const tmc::ControlParams p = shared::read().cfg.params;
    AsyncResponseStream* o = rq->beginResponseStream("application/json");
    o->addHeader("Cache-Control", "no-store");
    o->print("[");
    for (int i = 0; i < kParamCount; ++i) {
        const ParamDesc& d = kParams[i];
        o->printf("%s{\"name\":\"%s\",\"label\":\"%s\",\"value\":%.6g,\"unit\":\"%s\",\"step\":%.6g,\"kind\":%d}",
                  i ? "," : "", d.name, d.label, getParam(p, i), d.unit, d.step,
                  (d.type == PType::Enum || d.type == PType::Bool) ? 1 : 0);
    }
    o->print("]");
    rq->send(o);
}

void handleSet(AsyncWebServerRequest* rq) {
    const char* name = arg(rq, "name");
    double v = 0;
    const int idx = name ? findParam(name) : -1;
    if (idx < 0) return reply(rq, false, "unknown parameter");
    if (!num(arg(rq, "value"), &v)) return reply(rq, false, "bad value");
    reply(rq, post(ReqType::SetParam, idx, v), "queued (clamped to the allowed range)");
}

void handleCmd(AsyncWebServerRequest* rq) {
    const char* c = arg(rq, "c");
    double v = 0;
    const bool hv = num(arg(rq, "v"), &v);
    if (!c) return reply(rq, false, "missing c");
    bool ok = false;
    if (!strcmp(c, "mode") && hv && v >= 0 && v <= 4) ok = post(ReqType::SetMode, static_cast<int32_t>(v));
    else if (!strcmp(c, "sp") && hv) ok = post(ReqType::SetSetpoint, 0, v);
    else if (!strcmp(c, "adj") && hv && v >= -5 && v <= 5) ok = post(ReqType::AdjustSetpoint, 0, v);
    else if (!strcmp(c, "boost") && hv && v >= 1 && v <= 240) ok = post(ReqType::StartBoost, static_cast<int32_t>(v));
    else if (!strcmp(c, "stop")) ok = post(ReqType::StopBoost);
    else if (!strcmp(c, "arrive")) ok = post(ReqType::Arrive);
    else if (!strcmp(c, "limp") && hv && v <= 0.30 + 1e-9) ok = post(ReqType::SetLimpLevel, 0, v);   // v < 0: automatic
    else if (!strcmp(c, "profile") && hv && v >= 0 && v <= 2)   // the three recovery_* parameters together
        ok = post(ReqType::SetProfile, static_cast<int32_t>(v));
    else if (!strcmp(c, "save")) ok = post(ReqType::SaveNow);
    else if (!strcmp(c, "return") && hv && v > 0 && v < 4294967295.0) {   // VIA until it is time to warm up; v2 = lead hours
        double lead = 0;
        num(arg(rq, "v2"), &lead);
        const uint32_t now = shared::read().unix_time;
        if (now == 0 || v <= now || v > static_cast<double>(now) + tmc::ReturnPlanner::kMaxAheadS)
            return reply(rq, false, "the return must be in the future (and the clock set)");
        ok = post(ReqType::SetReturn, lead >= 1 && lead <= 48 ? static_cast<int32_t>(lead) : 0, 1.0, static_cast<uint32_t>(v));
    }
    else if (!strcmp(c, "return_off")) ok = post(ReqType::CancelReturn);
    else if (!strcmp(c, "window_resume")) ok = post(ReqType::ResumeWindow);
    else if (!strcmp(c, "reset_learning") && hv && v >= 1 && v <= 7) ok = post(ReqType::ResetLearning, static_cast<int32_t>(v));
    else if (!strcmp(c, "led") || !strcmp(c, "power")) {   // each field optional (-1 = unchanged)
        Request r;
        double x = 0;
        auto opt = [&](const char* name, double lo, double hi, double scale) -> int16_t {
            return num(arg(rq, name), &x) && x >= lo && x <= hi ? static_cast<int16_t>(x * scale + 0.5) : -1;
        };
        if (!strcmp(c, "led")) {
            r.type = ReqType::SetLed;
            r.v[0] = opt("en", 0, 1, 1);
            r.v[1] = opt("br", 1, 255, 1);
            r.v[2] = opt("per", 400, 10000, 1);
            r.v[3] = opt("pul", 100, 10000, 1);
            r.v[4] = opt("idle", 0, 1, 1);
            r.v[5] = opt("dim", 0, 1, 1);
        } else {
            r.type = ReqType::SetPower;
            r.v[0] = opt("eco", 0, 1, 1);
            r.v[1] = opt("tx", 2, 19.5, 4);   // dBm -> quarter dBm
        }
        ok = shared::postRequest(r, 0);
    } else if (!strcmp(c, "node_ota") || !strcmp(c, "fw_sd")) {
        if (web::updateWindowLeftS() == 0) return reply(rq, false, "enable updates on the thermostat first (MANUTENZIONE -> AGGIORNA BASE)");
        if (!strcmp(c, "node_ota")) {
            ok = radio_base::sendCommand(tmp::kCmdOta);
            return reply(rq, ok, ok ? "sent: the sensor updates after its next report (1-2 min)" : "no room sensor paired");
        }
        char msg[80];
        const char* path = arg(rq, "path");
        ok = fw_update::startFromSd(path ? path : "/fw/base_cyd.bin", msg, sizeof msg);
        return reply(rq, ok, msg);
    }
    else if (!strcmp(c, "pair")) { radio_base::openPairing(); ok = true; }   // 60 s window, like the touch screen
    else if (!strcmp(c, "time") && hv && v > 0 && v < 4294967295.0 && tmu::plausibleUnix(static_cast<uint32_t>(v)))
        ok = post(ReqType::SetTime, 0, 0.0, static_cast<uint32_t>(v));
    else if (!strcmp(c, "sched")) {      // one rule for all days: v = Comfort start, v2 = Night start (minutes)
        double n = 0;
        if (hv && num(arg(rq, "v2"), &n) && v >= 0 && v < 1440 && n >= 0 && n < 1440 && static_cast<int>(v) != static_cast<int>(n)) {
            tmc::WeekSchedule w;
            for (auto& d : w.day) {
                d.n = 2;
                d.slot[0] = {static_cast<uint16_t>(v), tmc::Period::Comfort};
                d.slot[1] = {static_cast<uint16_t>(n), tmc::Period::Night};
            }
            w.sanitize();
            shared::postSchedule(w);
            ok = true;
        }
    } else if (!strcmp(c, "screen")) {   // v = timeout s, v2 = max, v3 = min, v4 = auto (each optional)
        Request r;
        r.type = ReqType::SetScreen;
        double x = 0;
        r.i = hv ? sat16(v, 0, 255) : 0;
        r.v[0] = num(arg(rq, "v2"), &x) ? sat16(x, 0, 255) : -1;
        r.v[1] = num(arg(rq, "v3"), &x) ? sat16(x, 0, 255) : -1;
        r.v[2] = num(arg(rq, "v4"), &x) ? static_cast<int16_t>(x != 0) : -1;
        ok = shared::postRequest(r, 0);
    }
    reply(rq, ok, ok ? "queued" : "bad command or value");
}
// GET /api/net: remote access, without any password.
void handleNet(AsyncWebServerRequest* rq) {
    const net::Shown c = net::shown();
    const net::View v = net::view();
    char it[64];
    net::stateIt(v, it, sizeof it);
    AsyncResponseStream* o = rq->beginResponseStream("application/json");
    o->addHeader("Cache-Control", "no-store");
    o->print("{");
    jstr(o, "state", net::stateName(v.state));
    jstr(o, "txt", it);
    jstr(o, "err", v.last_error);
    jstr(o, "ssid", v.ssid);
    jstr(o, "host", c.host);
    jstr(o, "dev", c.device);
    o->printf("\"en\":%s,\"ready\":%s,\"port\":%u,\"rssi\":%d,\"ch\":%u,\"online_s\":%lu,\"retry_s\":%lu,\"sent_kb\":%lu,",
              c.enabled ? "true" : "false", c.ready ? "true" : "false", c.port, v.rssi, radio_base::channel(),
              static_cast<unsigned long>(v.online_s), static_cast<unsigned long>(v.retry_s), static_cast<unsigned long>(v.sent_kb));
    for (int i = 0; i < tmy::kNets; ++i) {
        const char k[] = {'w', static_cast<char>('0' + i), 0};
        jstr(o, k, c.ssid[i]);
    }
    o->printf("\"heap\":%lu,\"heap_min\":%lu,\"heap_big\":%lu}", static_cast<unsigned long>(ESP.getFreeHeap()),
              static_cast<unsigned long>(ESP.getMinFreeHeap()), static_cast<unsigned long>(ESP.getMaxAllocHeap()));
    rq->send(o);
}

// POST /api/net a=on|off | a=wifi&slot=&ssid=&pass= | a=vps&text=<from tmctl.py> | a=host&host=&port=
void handleNetSet(AsyncWebServerRequest* rq) {
    const char* a = arg(rq, "a");
    char msg[64] = "bad request";
    bool ok = false;
    double x = 0;
    if (!a) return reply(rq, false, msg);
    if (!strcmp(a, "on") || !strcmp(a, "off")) {
        ok = net::setEnabled(!strcmp(a, "on"));
        strcpy(msg, ok ? "saved" : "not saved");
    } else if (!strcmp(a, "wifi") && num(arg(rq, "slot"), &x) && arg(rq, "ssid")) {
        ok = net::setWifi(static_cast<int>(x), arg(rq, "ssid"), arg(rq, "pass"), msg, sizeof msg);
    } else if (!strcmp(a, "vps") && arg(rq, "text")) {
        ok = net::setBrokerText(arg(rq, "text"), msg, sizeof msg);
    } else if (!strcmp(a, "host") && arg(rq, "host") && num(arg(rq, "port"), &x) && x >= 1 && x <= 65535) {
        ok = net::setHost(arg(rq, "host"), static_cast<uint16_t>(x), msg, sizeof msg);
    }
    reply(rq, ok, msg);
}

// Only plain names under the three folders the page works with.
bool safeSdPath(const char* p) {
    if (!p || (strncmp(p, "/log", 4) && strncmp(p, "/fw", 3) && strncmp(p, "/www", 4))) return false;
    if (strstr(p, "..") || strlen(p) > 64) return false;
    for (const char* c = p; *c; ++c)
        if (!(isalnum(static_cast<unsigned char>(*c)) || *c == '/' || *c == '_' || *c == '-' || *c == '.')) return false;
    return true;
}

// GET /api/files?dir=/log : {"dir":"/log","files":[{"name":..,"size":..,"dir":..},..]}
void handleFiles(AsyncWebServerRequest* rq) {
    const char* dir = arg(rq, "dir");
    if (!dir) dir = "/log";
    if (!safeSdPath(dir)) return reply(rq, false, "bad dir");
    if (!logger::sdOk()) return reply(rq, false, "no SD card");
    File d = SD.open(dir);
    AsyncResponseStream* o = rq->beginResponseStream("application/json");
    o->addHeader("Cache-Control", "no-store");
    o->printf("{\"dir\":\"%s\",\"files\":[", dir);
    int n = 0;
    if (d && d.isDirectory()) {
        for (File f = d.openNextFile(); f && n < 400; f = d.openNextFile()) {
            const char* name = f.name();
            const char* slash = strrchr(name, '/');
            o->printf("%s{\"name\":\"%s\",\"size\":%lu,\"dir\":%s}", n ? "," : "", slash ? slash + 1 : name,
                      static_cast<unsigned long>(f.size()), f.isDirectory() ? "true" : "false");
            ++n;
            f.close();
        }
    }
    if (d) d.close();
    o->print("]}");
    rq->send(o);
}

// GET /api/file?path=/log/2026-12-05.csv : download
void handleFile(AsyncWebServerRequest* rq) {
    const char* path = arg(rq, "path");
    if (!safeSdPath(path)) return reply(rq, false, "bad path");
    if (!logger::sdOk() || !SD.exists(path)) {
        rq->send(404, "text/plain", "not found");
        return;
    }
    const bool csv = strstr(path, ".csv") != nullptr;
    rq->send(SD, path, csv ? "text/csv" : "application/octet-stream", true);
}

// POST /api/upload?dir=fw|www, multipart field "file": saved as /<dir>/<filename>.
void uploadDone(AsyncWebServerRequest* rq) {
    if (g_up_denied) rq->send(403, "application/json", "{\"ok\":false,\"msg\":\"enable updates on the thermostat first (MANUTENZIONE -> AGGIORNA BASE)\"}");
    else reply(rq, g_up_ok, g_up_msg[0] ? g_up_msg : (g_up_ok ? "saved" : "upload failed"));
    g_up_denied = false;
    g_up_ok = false;
    g_up_msg[0] = 0;
}

void uploadChunk(AsyncWebServerRequest* rq, String filename, size_t index, uint8_t* data, size_t len, bool final) {
    if (index == 0) {
        if (g_up_file) g_up_file.close();
        g_up_msg[0] = 0;
        g_up_denied = web::updateWindowLeftS() == 0;
        g_up_ok = false;
        if (g_up_denied) return;
        const char* dir = arg(rq, "dir");
        const char* folder = (dir && !strcmp(dir, "www")) ? "/www" : "/fw";
        char path[72];
        snprintf(path, sizeof path, "%s/%s", folder, filename.c_str());
        if (!safeSdPath(path) || filename.length() == 0 || filename.length() > 40) {
            snprintf(g_up_msg, sizeof g_up_msg, "bad file name (letters, digits, _ - . only)");
            return;
        }
        if (!logger::sdOk()) {
            snprintf(g_up_msg, sizeof g_up_msg, "no SD card");
            return;
        }
        SD.mkdir(folder);
        SD.remove(path);
        g_up_file = SD.open(path, FILE_WRITE);
        g_up_ok = static_cast<bool>(g_up_file);
        snprintf(g_up_msg, sizeof g_up_msg, "%s %s", g_up_ok ? "saving" : "cannot create", path);
        Serial.printf("[web] upload to %s\n", path);
    }
    if (g_up_ok && len && g_up_file.write(data, len) != len) {
        g_up_ok = false;
        snprintf(g_up_msg, sizeof g_up_msg, "SD write failed (card full?)");
    }
    if (final && g_up_file) {
        const size_t total = g_up_file.size();
        char name[48];
        snprintf(name, sizeof name, "%s", g_up_file.path());
        g_up_file.close();
        if (g_up_ok) snprintf(g_up_msg, sizeof g_up_msg, "saved %s (%lu bytes)", name, static_cast<unsigned long>(total));
        Serial.printf("[web] upload %s\n", g_up_msg);
    }
}

}  // namespace

namespace web {

// Only for phones on the thermostat's own Wi-Fi. While the base is also on the house's Wi-Fi the server
// can be reached from there too, and the page has no PIN (D28). A filter, not a check in the handler:
// upload handlers run while the body arrives.
bool ownWifi(AsyncWebServerRequest* rq) { return rq->client()->localIP() == WiFi.softAPIP(); }

void begin() {
    // A page on the SD card (/www/index.html) replaces the built-in one, so the page can be
    // updated without a firmware update; /?builtin=1 always gives the built-in page.
    g_srv.on("/api/net", HTTP_GET, handleNet).setFilter(ownWifi);
    g_srv.on("/api/net", HTTP_POST, handleNetSet).setFilter(ownWifi);
    g_srv.on("/", HTTP_GET, [](AsyncWebServerRequest* rq) {
        if (!rq->hasParam("builtin") && logger::sdOk() && SD.exists("/www/index.html")) {
            rq->send(SD, "/www/index.html", "text/html; charset=utf-8");
            return;
        }
        rq->send(200, "text/html; charset=utf-8", kWebPage);
    }).setFilter(ownWifi);
    g_srv.on("/api/files", HTTP_GET, handleFiles).setFilter(ownWifi);
    g_srv.on("/api/file", HTTP_GET, handleFile).setFilter(ownWifi);
    g_srv.on("/api/upload", HTTP_POST, uploadDone, uploadChunk).setFilter(ownWifi);
    g_srv.on("/api/status", HTTP_GET, handleStatus).setFilter(ownWifi);
    g_srv.on("/api/params", HTTP_GET, handleParams).setFilter(ownWifi);
    g_srv.on("/api/history", HTTP_GET, handleHistory).setFilter(ownWifi);
    g_srv.on("/api/set", HTTP_POST, handleSet).setFilter(ownWifi);
    g_srv.on("/api/cmd", HTTP_POST, handleCmd).setFilter(ownWifi);
    // Firmware update: upload the base's firmware.bin. It is written to the spare app slot and
    // checked by the Update library; only a complete, valid image is activated. The reboot goes
    // through the control task (settings saved; the valve closes and the 5 min boot pause applies).
    g_srv.on(
        "/api/update", HTTP_POST,
        [](AsyncWebServerRequest* rq) {
            const bool ok = g_ota_ok && Update.isFinished() && !Update.hasError();
            if (g_ota_denied) reply(rq, false, "update not enabled: MANUTENZIONE -> AGGIORNA BASE on the thermostat");
            else reply(rq, ok, ok ? "update written, restarting" : "update failed, old firmware kept");
            g_ota_denied = false;
            if (ok) post(ReqType::Reboot);
            g_ota_ok = false;
        },
        [](AsyncWebServerRequest*, String, size_t index, uint8_t* data, size_t len, bool final) {
            if (index == 0) {
                Update.abort();   // drop a previous broken upload
                g_ota_denied = web::updateWindowLeftS() == 0 || fw_update::busy();
                if (g_ota_denied) Serial.println("[ota] upload REFUSED: not enabled on the device (MANUTENZIONE -> AGGIORNA BASE)");
                g_ota_ok = !g_ota_denied && len > 0 && data[0] == 0xE9 && Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH);
                Serial.printf("[ota] upload started: %s\n", g_ota_ok ? "ok" : "REJECTED (not an ESP32 image?)");
            }
            if (g_ota_ok && len && Update.write(data, len) != len) g_ota_ok = false;
            if (final && g_ota_ok) g_ota_ok = Update.end(true);
            if (final && !g_ota_denied) Serial.printf("[ota] upload finished: %s\n", g_ota_ok ? "ok" : "FAILED");
            if (final && g_ota_ok) web::allowUpdate(0);   // one image per window
        }).setFilter(ownWifi);
    // /fw/<image>.bin for the room node's OTA (ota.h on the node); only inside the update window
    // (a node image carries the radio key)
    g_srv.onNotFound([](AsyncWebServerRequest* rq) {
        if (!ownWifi(rq)) { rq->send(404, "text/plain", "not found"); return; }
        const String& u = rq->url();
        if (u.startsWith("/fw/") && safeSdPath(u.c_str()) && web::updateWindowLeftS() > 0 && logger::sdOk() && SD.exists(u)) {
            Serial.printf("[web] serving %s\n", u.c_str());
            rq->send(SD, u, "application/octet-stream");
            return;
        }
        rq->send(404, "text/plain", "not found");
    });
    g_srv.begin();
    Serial.println("[web] http://192.168.4.1");
}

void allowUpdate(uint32_t minutes) {
    g_ota_until_ms = millis() + minutes * 60000u;
    g_ota_window = minutes > 0;
    Serial.printf("[ota] firmware upload %s\n", minutes ? "enabled for a few minutes" : "disabled");
}

uint32_t updateWindowLeftS() {
    if (!g_ota_window) return 0;
    const int32_t left = static_cast<int32_t>(g_ota_until_ms.load() - millis());
    if (left <= 0) {
        g_ota_window = false;
        return 0;
    }
    return static_cast<uint32_t>(left) / 1000u + 1u;
}

}  // namespace web
