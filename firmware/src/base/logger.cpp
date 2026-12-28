#include "logger.h"
#include <FS.h>
#include <SD.h>
#include <SPI.h>
#include <time.h>
#include <atomic>
#include <esp_random.h>
#include "base_config.h"
#include "timekeeper.h"
#include "tm_sync.h"
#include "tm_util.h"

namespace {

struct SampleRec {
    uint32_t uptime_s;
    float t_ctrl, t_room, rh, t_base, t_base_corr, offset, sp, u, p, i, dew_c;
    uint32_t billed_today_s, pulses_today, node_age_s;
    uint16_t alarms;
    uint8_t src, mode, period, boost, valve, reason, limp, hum, arrival;
    int8_t rssi, light;
    bool room_ok, base_ok;
    // health and detection (fw 0.10)
    float chip_c;
    uint16_t cpu_mhz, node_bat_mv, node_err, node_err_total;
    int8_t node_bat_pct;
    uint8_t held, window, limp_profile, node_sensor_err;
    uint32_t boot;
    uint8_t time_src;
    // bench simulation (sim.h): the line goes to /log/sim-YYYY-MM-DD.csv with these columns
    bool sim;
    uint8_t sim_ambient, sim_valve;
    float sim_air, sim_mass, sim_ret, sim_out, sim_power_w, real_c, sim_heat_kwh;
    uint32_t sim_open_s;
};

enum class Kind : uint8_t { Sample, Event, Text };

struct LogItem {
    Kind kind;
    uint32_t unix;
    union {
        SampleRec s;
        tmc::Event e;
        char text[96];
    };
    LogItem() : kind(Kind::Text), unix(0), text{} {}
};

QueueHandle_t g_q = nullptr;
SemaphoreHandle_t g_sd_mtx = nullptr;   // the logger task and the console read-back (ls/cat) share the card
SPIClass g_spi(VSPI);
volatile bool g_ok = false;
std::atomic<uint32_t> g_dropped{0};
std::atomic<uint32_t> g_beat_ms{0};     // logger task heartbeat (sdOk() is false if it hangs)
char g_last_day[16] = "";
uint32_t g_boot = 0;
std::atomic<uint32_t> g_card{0};         // random number of this card (/log/card.id), 0 = no card
std::atomic<uint32_t> g_mounts{0};       // +1 at every mount: a file list started before is void
bool g_nt_used = false, g_nt_anchored = false;   // lines without a clock were written in this boot
portMUX_TYPE g_cur_mux = portMUX_INITIALIZER_UNLOCKED;
logger::CurFile g_cur[2];                // files being written: [0] minutes, [1] events
// Files that got their header in this boot: a new firmware may add columns, so the first line
// after a boot repeats the header (tools/analysis/tm_logs.py reads repeated headers by name).
char g_hdr_done[4][40] = {};

constexpr const char* kSampleHeader =
    "unix,local,uptime_s,t_ctrl,src,t_room,rh,t_base,t_base_corr,offset,sp,mode,period,boost,u,p,i,valve,reason,"
    "billed_today_s,pulses_today,alarms,limp,humidity,dew_c,rssi,node_age_s,arrival,light_pct,"
    "held,window,limp_profile,chip_c,cpu_mhz,node_bat_mv,node_bat_pct,node_sensor_err,node_err,node_err_total,boot,time_src\n";
// simulated minutes: same columns, then the model's (never mixed with the real days)
constexpr const char* kSimHeader =
    "unix,local,uptime_s,t_ctrl,src,t_room,rh,t_base,t_base_corr,offset,sp,mode,period,boost,u,p,i,valve,reason,"
    "billed_today_s,pulses_today,alarms,limp,humidity,dew_c,rssi,node_age_s,arrival,light_pct,"
    "held,window,limp_profile,chip_c,cpu_mhz,node_bat_mv,node_bat_pct,node_sensor_err,node_err,node_err_total,boot,time_src,"
    "sim_ambient,sim_air,sim_mass,sim_return,sim_out,sim_power_w,sim_valve,sim_open_s,sim_heat_kwh,real_room\n";
constexpr const char* kEventHeader = "unix,local,uptime_s,event,a,b,x,y\n";

const char* eventName(tmc::EventType t) {
    switch (t) {
        case tmc::EventType::ValveOpen: return "valve_open";
        case tmc::EventType::ValveClose: return "valve_close";
        case tmc::EventType::ModeChange: return "mode";
        case tmc::EventType::SetpointChange: return "setpoint";
        case tmc::EventType::SourceChange: return "source";
        case tmc::EventType::LimpEnter: return "limp_on";
        case tmc::EventType::LimpExit: return "limp_off";
        case tmc::EventType::AlarmOn: return "alarm_on";
        case tmc::EventType::AlarmOff: return "alarm_off";
        case tmc::EventType::DayRollover: return "day";
        case tmc::EventType::Boot: return "boot";
        case tmc::EventType::Arrival: return "arrival";
        case tmc::EventType::Window: return "window";
    }
    return "?";
}

// Every card gets a number the first time it is used: the copy on the VPS keeps cards apart.
uint32_t cardIdOnCard() {
    char b[12] = "";
    File f = SD.open("/log/card.id", FILE_READ);
    if (f) {
        const size_t n = f.readBytes(b, 8);
        f.close();
        b[n] = 0;
        const uint32_t v = static_cast<uint32_t>(strtoul(b, nullptr, 16));
        if (n == 8 && v) return v;
    }
    const uint32_t v = esp_random() | 1u;
    f = SD.open("/log/card.id", FILE_WRITE);
    if (!f) return 0;
    f.printf("%08lx\n", static_cast<unsigned long>(v));
    f.close();
    return v;
}

bool mount() {
    g_spi.begin(cfg::kPinSdSck, cfg::kPinSdMiso, cfg::kPinSdMosi, cfg::kPinSdCs);
    if (!SD.begin(cfg::kPinSdCs, g_spi, 10000000, "/sd", 4)) {   // 4 open files: log, list, copy to the VPS, web
        SD.end();
        return false;
    }
    if (SD.cardType() == CARD_NONE) {
        SD.end();
        return false;
    }
    if (!SD.exists("/log")) SD.mkdir("/log");
    g_card = cardIdOnCard();
    ++g_mounts;
    Serial.printf("[log] SD mounted, %llu MB\n", static_cast<unsigned long long>(SD.cardSize() >> 20));
    return true;
}

void unmount() {
    SD.end();
    g_ok = false;
    Serial.println("[log] SD write failed: logging paused (retry every minute)");
}

// "2026-11-09 21:30:00" (local) or "" when the time is unknown.
void localStamp(uint32_t unix, char* out, size_t n) {
    if (unix == 0) { out[0] = 0; return; }
    const time_t t = static_cast<time_t>(unix);
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(out, n, "%Y-%m-%d %H:%M:%S", &lt);
}

bool appendLine(const char* path, const char* header, const char* line) {
    File f = SD.open(path, FILE_APPEND);
    if (!f) return false;
    bool ok = true;
    bool need_hdr = header && f.size() == 0;
    if (header && !need_hdr) {   // existing file: repeat the header once per boot
        need_hdr = true;
        for (auto& h : g_hdr_done)
            if (strcmp(h, path) == 0) need_hdr = false;
    }
    if (need_hdr) {
        ok = f.print(header) == strlen(header);
        bool stored = false;
        for (auto& h : g_hdr_done)
            if (!stored && (h[0] == 0 || strcmp(h, path) == 0)) { strncpy(h, path, sizeof h - 1); stored = true; }
        if (!stored) { memmove(g_hdr_done[0], g_hdr_done[1], sizeof g_hdr_done - sizeof g_hdr_done[0]); strncpy(g_hdr_done[3], path, 39); }
    }
    ok = ok && f.print(line) == strlen(line);
    const uint32_t size = static_cast<uint32_t>(f.size());
    f.close();
    const char* name = strrchr(path, '/') + 1;
    if (tmy::logNameOk(name)) {
        portENTER_CRITICAL(&g_cur_mux);
        logger::CurFile& c = g_cur[strncmp(name, "ev-", 3) == 0 ? 1 : 0];
        strncpy(c.name, name, sizeof c.name - 1);
        c.size = size;
        portEXIT_CRITICAL(&g_cur_mux);
    }
    return ok;
}

// Keep 10 % of the card free: delete the oldest daily files (once per day).
void housekeeping() {
    const uint64_t total = SD.totalBytes();
    if (total == 0) return;
    for (int pass = 0; pass < 10 && SD.usedBytes() > total / 10 * 9; ++pass) {
        File dir = SD.open("/log");
        if (!dir) return;
        char oldest[32] = "";
        for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
            const char* n = e.name();
            if (!e.isDirectory() && strlen(n) == 14 && n[0] == '2' && strcmp(n + 10, ".csv") == 0 &&
                (oldest[0] == 0 || strcmp(n, oldest) < 0))
                strncpy(oldest, n, sizeof oldest - 1);
            e.close();
        }
        dir.close();
        if (!oldest[0] || strcmp(oldest, g_last_day) >= 0) return;   // never delete today's file
        char path[48];
        snprintf(path, sizeof path, "/log/%s", oldest);
        Serial.printf("[log] card nearly full: removing %s\n", path);
        SD.remove(path);
    }
}

void fmtFloat(char* out, size_t n, float v, bool valid, int dec) {
    if (!valid) out[0] = 0;
    else snprintf(out, n, "%.*f", dec, static_cast<double>(v));
}

bool write(const LogItem& it) {
    char local[24];
    localStamp(it.unix, local, sizeof local);
    char line[512];
    if (it.kind == Kind::Sample) {
        const SampleRec& s = it.s;
        char day[16] = "notime";
        if (it.unix) memcpy(day, local, 10), day[10] = 0;
        if (strcmp(day, g_last_day) != 0) {
            strncpy(g_last_day, day, sizeof g_last_day - 1);
            if (it.unix) housekeeping();
        }
        char tc[12], tr[12], rh[12], tb[12], tbc[12], dew[12], lp[8] = "";
        if (s.light >= 0) snprintf(lp, sizeof lp, "%d", s.light);
        fmtFloat(tc, sizeof tc, s.t_ctrl, s.src != 0, 2);
        fmtFloat(tr, sizeof tr, s.t_room, s.room_ok, 2);
        fmtFloat(rh, sizeof rh, s.rh, s.rh >= 0.0f, 1);
        fmtFloat(tb, sizeof tb, s.t_base, s.base_ok, 2);
        fmtFloat(tbc, sizeof tbc, s.t_base_corr, s.base_ok, 2);
        fmtFloat(dew, sizeof dew, s.dew_c, s.rh >= 0.0f, 1);
        snprintf(line, sizeof line,
                 "%lu,%s,%lu,%s,%u,%s,%s,%s,%s,%.3f,%.2f,%u,%u,%u,%.4f,%.4f,%.4f,%u,%u,%lu,%lu,%u,%u,%u,%s,%d,%ld,%u,%s\n",
                 static_cast<unsigned long>(it.unix), local, static_cast<unsigned long>(s.uptime_s), tc, s.src, tr, rh,
                 tb, tbc, static_cast<double>(s.offset), static_cast<double>(s.sp), s.mode, s.period, s.boost,
                 static_cast<double>(s.u), static_cast<double>(s.p), static_cast<double>(s.i), s.valve, s.reason,
                 static_cast<unsigned long>(s.billed_today_s), static_cast<unsigned long>(s.pulses_today), s.alarms,
                 s.limp, s.hum, dew, s.rssi, s.node_age_s == UINT32_MAX ? -1L : static_cast<long>(s.node_age_s),
                 s.arrival, lp);
        {   // fw 0.10 columns (before the simulation's)
            const size_t n = strlen(line) - 1;
            char bp[8] = "", bm[8] = "";
            if (s.node_bat_pct >= 0) snprintf(bp, sizeof bp, "%d", s.node_bat_pct);
            if (s.node_bat_mv) snprintf(bm, sizeof bm, "%u", s.node_bat_mv);
            snprintf(line + n, sizeof line - n, ",%u,%u,%u,%.1f,%u,%s,%s,%u,%u,%u,%lu,%u\n", s.held, s.window, s.limp_profile,
                     static_cast<double>(s.chip_c), s.cpu_mhz, bm, bp, s.node_sensor_err, s.node_err, s.node_err_total,
                     static_cast<unsigned long>(s.boot), s.time_src);
        }
        char path[40];
        if (s.sim) {
            const size_t n = strlen(line) - 1;   // replace the newline with the model's columns
            char rc[12];
            fmtFloat(rc, sizeof rc, s.real_c, s.real_c > -100.0f, 2);
            snprintf(line + n, sizeof line - n, ",%u,%.3f,%.3f,%.2f,%.2f,%.0f,%u,%lu,%.3f,%s\n", s.sim_ambient,
                     static_cast<double>(s.sim_air), static_cast<double>(s.sim_mass), static_cast<double>(s.sim_ret),
                     static_cast<double>(s.sim_out), static_cast<double>(s.sim_power_w), s.sim_valve,
                     static_cast<unsigned long>(s.sim_open_s), static_cast<double>(s.sim_heat_kwh), rc);
            snprintf(path, sizeof path, "/log/sim-%s.csv", day);
            return appendLine(path, kSimHeader, line);
        }
        if (!it.unix) {   // no clock: one file per boot, dated afterwards from its anchor line
            snprintf(path, sizeof path, "/log/nt-%lu.csv", static_cast<unsigned long>(g_boot));
            g_nt_used = true;
            return appendLine(path, kSampleHeader, line);
        }
        if (g_nt_used && !g_nt_anchored && s.time_src != static_cast<uint8_t>(TimeSrc::SdBackup)) {
            char anchor[64], nt[40];
            snprintf(nt, sizeof nt, "/log/nt-%lu.csv", static_cast<unsigned long>(g_boot));
            snprintf(anchor, sizeof anchor, "#anchor,%lu,%lu,%lu\n", static_cast<unsigned long>(s.boot),
                     static_cast<unsigned long>(it.unix), static_cast<unsigned long>(s.uptime_s));
            g_nt_anchored = appendLine(nt, nullptr, anchor);
        }
        snprintf(path, sizeof path, "/log/%s.csv", day);
        return appendLine(path, kSampleHeader, line);
    }
    // events: one file a day (or per boot without a clock), so files only grow and keep their name
    char epath[40];
    if (it.unix) snprintf(epath, sizeof epath, "/log/ev-%.10s.csv", local);
    else snprintf(epath, sizeof epath, "/log/ev-nt-%lu.csv", static_cast<unsigned long>(g_boot));
    if (it.kind == Kind::Event) {
        const tmc::Event& e = it.e;
        snprintf(line, sizeof line, "%lu,%s,%lu,%s,%u,%u,%.3f,%.3f\n", static_cast<unsigned long>(it.unix), local,
                 static_cast<unsigned long>(e.uptime_ms / 1000u), eventName(e.type), e.a, e.b, static_cast<double>(e.x),
                 static_cast<double>(e.y));
        return appendLine(epath, kEventHeader, line);
    }
    snprintf(line, sizeof line, "%lu,%s,%lu,text,0,0,0,0,%s\n", static_cast<unsigned long>(it.unix), local,
             static_cast<unsigned long>(millis() / 1000u), it.text);
    return appendLine(epath, kEventHeader, line);
}

// ---- time backup on the card ----
// /time.txt = "TMTIME,<unix utc>\n", rewritten every minute while the clock is valid. After a
// power cut with no node RTC and no phone, the base starts from it (behind by the length of the
// cut) instead of not knowing the date at all; any real source replaces it at once.
// Written to /time.tmp and renamed, so a cut while writing leaves one of the two readable.
constexpr const char* kTimeFile = "/time.txt";
constexpr const char* kTimeTmp = "/time.tmp";
constexpr uint32_t kTimeSaveMs = 60000;

uint32_t readTimeFile(const char* path) {
    File f = SD.open(path, FILE_READ);
    if (!f) return 0;
    char buf[32] = {};
    const size_t n = f.readBytes(buf, sizeof buf - 1);
    f.close();
    buf[n] = 0;
    if (strncmp(buf, "TMTIME,", 7) != 0) return 0;
    char* end = nullptr;
    const unsigned long v = strtoul(buf + 7, &end, 10);
    if (end == buf + 7 || (*end != '\n' && *end != '\r' && *end != 0)) return 0;
    const uint32_t t = static_cast<uint32_t>(v);
    return tmu::plausibleUnix(t) ? t : 0;
}

void restoreTime() {
    if (timekeeper::valid()) return;   // kept across a soft reset, or already set by a node
    const uint32_t a = readTimeFile(kTimeFile), b = readTimeFile(kTimeTmp);
    const uint32_t t = a > b ? a : b;
    if (!t) return;
    if (timekeeper::offer(TimeSrc::SdBackup, t)) {
        Serial.println("[time] restored from the SD card: approximate until the room node or the phone sets it");
        logger::text("time restored from SD (approximate)", t);
    }
}

bool saveTime() {
    const uint32_t t = timekeeper::now();
    if (!t) return true;
    File f = SD.open(kTimeTmp, FILE_WRITE);
    if (!f) return false;
    char buf[32];
    const int n = snprintf(buf, sizeof buf, "TMTIME,%lu\n", static_cast<unsigned long>(t));
    const bool ok = f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n)) == static_cast<size_t>(n);
    f.close();
    if (!ok) return false;
    SD.remove(kTimeFile);
    return SD.rename(kTimeTmp, kTimeFile);
}

// One pass of the logger task, with the card mutex held.
void taskStep(bool got, const LogItem& it, uint32_t* last_try, uint32_t* last_time_save) {
    if (!g_ok && millis() - *last_try >= 60000u) {
        *last_try = millis();
        g_ok = mount();
        if (g_ok) restoreTime();
    }
    if (g_ok && millis() - *last_time_save >= kTimeSaveMs) {
        *last_time_save = millis();
        if (!saveTime()) {
            unmount();
            *last_try = millis();
            return;
        }
    }
    if (!got || !g_ok) return;   // no card: the line is dropped
    if (!write(it)) {
        unmount();
        *last_try = millis();
    }
}

// Standard CRC-32 (zlib / Python zlib.crc32), for the console read-back.
uint32_t crc32z(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t k = 0; k < n; ++k) {
        c ^= p[k];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

bool safePath(const char* p) { return p && p[0] == '/' && !strstr(p, ".."); }

uint32_t crc32Update(uint32_t c, const uint8_t* p, size_t n) {   // c = running ~crc
    for (size_t k = 0; k < n; ++k) {
        c ^= p[k];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return c;
}

// console 'put' state (one transfer at a time, console task only)
struct PutState {
    bool active = false;
    char path[64] = "";
    char part[72] = "";
    uint32_t size = 0, pos = 0, crc = 0xFFFFFFFFu, last_ms = 0;
    File f;
} g_put;

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void task(void*) {
    uint32_t last_try = millis();
    uint32_t last_time_save = millis();
    if (g_ok) restoreTime();
    LogItem it;
    for (;;) {
        const bool got = xQueueReceive(g_q, &it, pdMS_TO_TICKS(5000)) == pdTRUE;
        g_beat_ms = millis();
        xSemaphoreTake(g_sd_mtx, portMAX_DELAY);
        taskStep(got, it, &last_try, &last_time_save);
        xSemaphoreGive(g_sd_mtx);
    }
}

void post(const LogItem& it) {
    if (!g_q || xQueueSend(g_q, &it, 0) != pdTRUE) ++g_dropped;
}
}  // namespace

namespace logger {

void begin(uint32_t boot) {
    g_boot = boot;
    g_q = xQueueCreate(24, sizeof(LogItem));
    g_sd_mtx = xSemaphoreCreateMutex();
    g_ok = mount();
    if (!g_ok) Serial.println("[log] no SD card: logging disabled (retry every minute)");
    xTaskCreatePinnedToCore(task, "logger", 6144, nullptr, 1, nullptr, 0);
}

void sample(const Snapshot& snap) {
    const tmc::Status& st = snap.st;
    LogItem it;
    it.kind = Kind::Sample;
    it.unix = snap.time_valid ? snap.unix_time : 0;
    SampleRec& s = it.s;
    s = SampleRec{};
    s.uptime_s = static_cast<uint32_t>(st.uptime_ms / 1000u);
    s.boot = snap.boot;
    s.time_src = static_cast<uint8_t>(snap.time_src);
    s.src = static_cast<uint8_t>(st.fusion.src);
    s.t_ctrl = static_cast<float>(st.fusion.t_c);
    s.room_ok = st.fusion.room_ok;
    s.base_ok = st.fusion.base_ok;
    s.t_room = static_cast<float>(st.fusion.t_room);
    s.rh = static_cast<float>(st.fusion.rh_room);
    s.t_base = static_cast<float>(st.fusion.t_base_raw);
    s.t_base_corr = static_cast<float>(st.fusion.t_base_corr);
    s.offset = static_cast<float>(st.fusion.offset);
    s.sp = static_cast<float>(st.sp);
    s.mode = static_cast<uint8_t>(snap.mode);
    s.period = static_cast<uint8_t>(st.period);
    s.boost = st.boost ? 1 : 0;
    s.u = static_cast<float>(st.u);
    s.p = static_cast<float>(st.p);
    s.i = static_cast<float>(st.i);
    s.valve = st.valve_open ? 1 : 0;
    s.reason = static_cast<uint8_t>(st.reason);
    s.billed_today_s = st.billed_today_s;
    s.pulses_today = st.pulses_today;
    s.alarms = st.alarms;
    s.limp = st.limp ? 1 : 0;
    s.hum = static_cast<uint8_t>(st.humidity);
    s.dew_c = static_cast<float>(st.dew_point_c);
    s.rssi = snap.node_rssi;
    s.node_age_s = snap.node_age_s;
    s.arrival = st.arrival ? 1 : 0;
    s.light = snap.light_pct;
    s.held = st.held ? 1 : 0;
    s.window = st.window_open ? 1 : 0;
    s.limp_profile = st.limp_profile ? 1 : 0;
    s.chip_c = snap.chip_c;
    s.cpu_mhz = snap.cpu_mhz;
    s.node_bat_pct = -1;
    if (snap.node.valid) {
        s.node_bat_mv = snap.node.battery_mv;
        s.node_bat_pct = snap.node.battery_pct;
        s.node_sensor_err = snap.node.sensor_error ? 1 : 0;
        s.node_err = snap.node.err_streak;
        s.node_err_total = snap.node.err_total;
    }
    const SimView& v = snap.sim;
    s.sim = v.active;
    if (v.active) {
        s.sim_ambient = v.fallback ? 2 : static_cast<uint8_t>(v.ambient);   // 0 real, 1 synthetic, 2 real->synthetic
        s.sim_air = v.air_c;
        s.sim_mass = v.mass_c;
        s.sim_ret = v.return_c;
        s.sim_out = v.out_c;
        s.sim_power_w = v.power_w;
        s.sim_valve = v.valve_open ? 1 : 0;
        s.sim_open_s = v.open_s;
        s.sim_heat_kwh = v.heat_kwh;
        s.real_c = v.real_ok ? v.real_c : -999.0f;
    }
    post(it);
}

void event(const tmc::Event& e, uint32_t unix_utc) {
    LogItem it;
    it.kind = Kind::Event;
    it.unix = unix_utc;
    it.e = e;
    post(it);
}

void text(const char* line, uint32_t unix_utc) {
    LogItem it;
    it.kind = Kind::Text;
    it.unix = unix_utc;
    strncpy(it.text, line, sizeof it.text - 1);
    it.text[sizeof it.text - 1] = 0;
    // CSV safety: no commas or newlines inside the free-text column
    for (char* c = it.text; *c; ++c)
        if (*c == ',' || *c == '\n' || *c == '\r') *c = ';';
    post(it);
}

// Card mounted AND the task alive (it wakes at least every 5 s; a write stuck on a dying card
// shows up here as "SD error" instead of a silent gap in the log).
bool sdOk() { return g_ok && (g_beat_ms == 0 || millis() - g_beat_ms < 60000u); }

bool lockCard(uint32_t wait_ms) {
    if (!g_sd_mtx || !g_ok) return false;
    if (xSemaphoreTake(g_sd_mtx, pdMS_TO_TICKS(wait_ms)) != pdTRUE) return false;
    if (!g_ok) { xSemaphoreGive(g_sd_mtx); return false; }
    return true;
}
void unlockCard() { xSemaphoreGive(g_sd_mtx); }
uint32_t dropped() { return g_dropped; }

uint32_t cardId() { return g_ok ? g_card.load() : 0; }

CurFile current(int i) {
    portENTER_CRITICAL(&g_cur_mux);
    const CurFile c = g_cur[i ? 1 : 0];
    portEXIT_CRITICAL(&g_cur_mux);
    return c;
}

int readPiece(const char* name, uint32_t offset, uint8_t* buf, size_t cap) {
    char path[48];
    if (!tmy::logNameOk(name)) return -1;
    snprintf(path, sizeof path, "/log/%s", name);
    if (!lockCard(3000)) return -1;
    int n = -1;
    File f = SD.open(path, FILE_READ);
    if (f && !f.isDirectory()) {
        const uint32_t size = static_cast<uint32_t>(f.size());
        n = 0;
        if (offset < size && f.seek(offset)) n = static_cast<int>(f.read(buf, size - offset < cap ? size - offset : cap));
    }
    if (f) f.close();
    unlockCard();
    return n;
}

// The folder is read a few files at a time, so the logger never waits long for the card.
bool ListReader::next(char* out, size_t cap, bool* last) {
    *last = false;
    size_t pos = 0;
    if (cap) out[0] = 0;
    if (!lockCard(3000)) return false;
    if (!open_) {
        dir_ = SD.open("/log");
        mount_ = g_mounts;
        open_ = true;
    }
    bool ok = dir_ && mount_ == g_mounts;
    while (ok && pos + 48 < cap) {
        File f = dir_.openNextFile();
        if (!f) { *last = true; break; }
        const char* slash = strrchr(f.name(), '/');
        const char* name = slash ? slash + 1 : f.name();
        if (!f.isDirectory() && tmy::logNameOk(name))
            pos += static_cast<size_t>(snprintf(out + pos, cap - pos, "%s;%lu\n", name, static_cast<unsigned long>(f.size())));
        f.close();
    }
    if (!ok || *last) {
        if (dir_) dir_.close();
        open_ = false;
    }
    unlockCard();
    return ok;
}

void putBegin(const char* path, uint32_t size) {
    if (!safePath(path) || strlen(path) >= sizeof g_put.path - 6) { Serial.println("ERR bad path"); return; }
    if (!lockCard(2000)) { Serial.println("ERR no SD card / busy"); return; }
    if (g_put.f) g_put.f.close();
    g_put = PutState{};
    strncpy(g_put.path, path, sizeof g_put.path - 1);
    snprintf(g_put.part, sizeof g_put.part, "%s.part", path);
    // create the folder chain (/fw/x.bin -> /fw)
    char dir[64];
    strncpy(dir, path, sizeof dir - 1);
    dir[sizeof dir - 1] = 0;
    for (char* s = dir + 1; (s = strchr(s, '/')) != nullptr; ++s) {
        *s = 0;
        SD.mkdir(dir);
        *s = '/';
    }
    SD.remove(g_put.part);
    g_put.f = SD.open(g_put.part, FILE_WRITE);
    unlockCard();
    if (!g_put.f) { Serial.printf("ERR cannot create %s\n", g_put.part); return; }
    g_put.active = true;
    g_put.size = size;
    g_put.last_ms = millis();
    Serial.printf("READY %s %lu\n", path, static_cast<unsigned long>(size));
}

void putChunk(uint32_t off, const char* hex, uint32_t crc) {
    if (!g_put.active) { Serial.println("ERR no put in progress"); return; }
    if (off != g_put.pos) { Serial.printf("ERR offset, expected %lu\n", static_cast<unsigned long>(g_put.pos)); return; }
    static uint8_t buf[300];
    size_t n = 0;
    for (const char* h = hex; h[0] && h[1] && n < sizeof buf; h += 2) {
        const int a = hexVal(h[0]), b = hexVal(h[1]);
        if (a < 0 || b < 0) { Serial.println("ERR hex"); return; }
        buf[n++] = static_cast<uint8_t>(a << 4 | b);
    }
    if (n == 0 || crc32z(buf, n) != crc) { Serial.println("ERR crc"); return; }   // the tool sends the line again
    if (!lockCard(2000)) { Serial.println("ERR SD busy"); return; }
    const bool ok = g_put.f.write(buf, n) == n;
    unlockCard();
    if (!ok) { Serial.println("ERR write (card full?)"); return; }
    g_put.crc = crc32Update(g_put.crc, buf, n);
    g_put.pos += static_cast<uint32_t>(n);
    g_put.last_ms = millis();
    Serial.printf("OK %lu\n", static_cast<unsigned long>(g_put.pos));
}

void putEnd(uint32_t crc) {
    if (!g_put.active) { Serial.println("ERR no put in progress"); return; }
    g_put.active = false;
    if (!lockCard(2000)) { Serial.println("ERR SD busy"); return; }
    g_put.f.close();
    const bool ok = g_put.pos == g_put.size && ~g_put.crc == crc;
    if (ok) {
        SD.remove(g_put.path);
        SD.rename(g_put.part, g_put.path);
    } else {
        SD.remove(g_put.part);
    }
    unlockCard();
    if (ok) Serial.printf("DONE %s %lu\n", g_put.path, static_cast<unsigned long>(g_put.pos));
    else Serial.printf("ERR file check failed (%lu of %lu bytes, crc %08lx)\n", static_cast<unsigned long>(g_put.pos),
                       static_cast<unsigned long>(g_put.size), static_cast<unsigned long>(~g_put.crc));
}

void list(const char* dir) {
    if (!safePath(dir)) { Serial.println("ERR path must start with /"); return; }
    if (!g_sd_mtx) { Serial.println("ERR logger not started"); return; }
    xSemaphoreTake(g_sd_mtx, portMAX_DELAY);
    if (!g_ok) {
        xSemaphoreGive(g_sd_mtx);
        Serial.println("ERR no SD card");
        return;
    }
    File d = SD.open(dir);
    if (!d || !d.isDirectory()) {
        if (d) d.close();
        xSemaphoreGive(g_sd_mtx);
        Serial.printf("ERR not a directory: %s\n", dir);
        return;
    }
    unsigned n = 0;
    for (File f = d.openNextFile(); f; f = d.openNextFile()) {
        Serial.printf("LS %s %lu%s\n", f.name(), static_cast<unsigned long>(f.size()), f.isDirectory() ? " dir" : "");
        f.close();
        ++n;
        feedLoopWDT();
    }
    d.close();
    xSemaphoreGive(g_sd_mtx);
    Serial.printf("OK %u entries in %s\n", n, dir);
}

// Hex lines "D <offset> <hex> <crc32>", so console lines from other tasks that land in between
// cannot corrupt the copy: tools/bench/pull_sd.py keeps only lines whose CRC matches and asks
// again from the first missing offset. The card is locked one 512-byte chunk at a time, so the
// logger task is never held up for long. The size is taken at the start (a log may still grow).
void dump(const char* path, uint32_t from) {
    if (!safePath(path)) { Serial.println("ERR path must start with /"); return; }
    if (!g_sd_mtx) { Serial.println("ERR logger not started"); return; }
    static uint8_t buf[512];
    static char hex[2 * sizeof buf + 1];
    uint32_t size = 0, pos = from;
    bool first = true;
    for (;;) {
        // Runs inside one loop() call: a large file takes longer than the loop watchdog
        // (enableLoopWDT, 10 s), which rebooted the base on the first pull (2026-12-04).
        feedLoopWDT();
        xSemaphoreTake(g_sd_mtx, portMAX_DELAY);
        if (!g_ok) {
            xSemaphoreGive(g_sd_mtx);
            Serial.println("ERR no SD card");
            return;
        }
        File f = SD.open(path, FILE_READ);
        if (!f || f.isDirectory()) {
            if (f) f.close();
            xSemaphoreGive(g_sd_mtx);
            Serial.printf("ERR cannot open %s\n", path);
            return;
        }
        if (first) size = static_cast<uint32_t>(f.size());
        size_t n = 0;
        if (pos < size && f.seek(pos)) {
            const uint32_t want = size - pos < sizeof buf ? size - pos : sizeof buf;
            n = f.read(buf, want);
        }
        f.close();
        xSemaphoreGive(g_sd_mtx);
        if (first) {
            Serial.printf("FILE %s %lu\n", path, static_cast<unsigned long>(size));
            first = false;
        }
        if (n == 0) break;
        static const char* kHex = "0123456789abcdef";
        for (size_t k = 0; k < n; ++k) {
            hex[2 * k] = kHex[buf[k] >> 4];
            hex[2 * k + 1] = kHex[buf[k] & 15];
        }
        hex[2 * n] = 0;
        Serial.printf("D %lu %s %08lx\n", static_cast<unsigned long>(pos), hex,
                      static_cast<unsigned long>(crc32z(buf, n)));
        pos += static_cast<uint32_t>(n);
    }
    Serial.printf("END %s %lu\n", path, static_cast<unsigned long>(pos));
}

}  // namespace logger
