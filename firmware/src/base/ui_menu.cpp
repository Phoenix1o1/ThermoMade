#include "ui_menu.h"
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <time.h>
#include "base_config.h"
#include "light.h"
#include "led.h"
#include "logger.h"
#include "net.h"
#include "param_table.h"
#include "radio_base.h"
#include "status_text.h"
#include "tm_deadline.h"
#include "tm_protocol.h"
#include "tm_util.h"
#include "web.h"

namespace {

lgfx::LGFX_Device* L = nullptr;
bool g_open = false;

constexpr uint16_t kBg = TFT_BLACK;
constexpr uint16_t kFg = TFT_WHITE;
constexpr uint16_t kDim = 0x8410;
constexpr uint16_t kAccent = 0xFD20;
constexpr uint16_t kBtn = 0x2945;
constexpr uint16_t kBtnOn = 0x04B3;
constexpr uint16_t kAlarm = 0xC000;
constexpr uint16_t kHead = 0x18E3;

enum Page : uint8_t { kStatus, kTime, kTemps, kSched, kSensors, kScreen, kLed, kAdvanced, kSim, kSystem, kMaint, kReturn, kNet, kPages };
const char* const kTitles[kPages] = {"STATO",    "DATA E ORA", "TEMPERATURE", "ORARIO",  "SENSORI",     "SCHERMO",
                                     "LED E RISPARMIO", "AVANZATE", "SIMULAZIONE", "SISTEMA", "MANUTENZIONE",
                                     "RITORNO", "RETE"};

enum class Kind : uint8_t { Empty, Text, Adjust, Buttons, Big };

// One screen row (40 px). Text: two lines. Adjust: label, value, [-] [+]. Buttons: one wide or
// two half buttons. Big: one large line with a highlighted part (time editor).
struct Row {
    Kind kind = Kind::Empty;
    char a[64] = "";
    char b[64] = "";
    uint8_t hot = 0;          // Buttons: bit0/1 = left/right teal (active), bit2/3 = left/right red (confirm)
    int8_t sel0 = -1, sel1 = -1;
    uint16_t col = kFg;
};
constexpr int kRows = 5;
constexpr int kRowY0 = 36;
constexpr int kRowH = 40;
constexpr int kAdjMinusX = 208, kAdjPlusX = 264;

// press codes
constexpr int kMinus = -1, kPlus = 1, kLeft = 10, kRight = 11;

Page g_page = kStatus;
Row g_shown[kRows];
bool g_shown_valid[kRows] = {};

// pending parameter edit (shown until the snapshot catches up)
int g_pend_idx = -1;
double g_pend_val = 0.0;
tmu::Deadline g_pend_until;

// two-tap confirmation
int g_confirm_key = -1;
tmu::Deadline g_confirm_until;

// short feedback line ("Ora impostata!") per page
char g_note[52] = "";
tmu::Deadline g_note_until;
Page g_note_page = kStatus;

struct TimeEdit { int Y = 2026, M = 1, D = 1, h = 12, m = 0, sel = 0; } g_te;
struct ReturnEdit { int Y = 2026, M = 1, D = 1, h = 18, sel = 0; } g_re;   // planned return: day and hour
struct SchedEdit { int day = 390, night = 1350; bool uniform = true; bool touched = false; } g_se;
// ORARIO: the posted week, until the snapshot shows it (else "NON salvato"); leaving with unsaved edits asks twice
tmc::WeekSchedule g_sched_sent;
bool g_sched_waiting = false;
tmu::Deadline g_sched_wait;
tmu::Deadline g_leave_until;
struct ScreenEdit { int timeout = 30, bmax = 180, bmin = 12, autob = 1; tmu::Deadline until; } g_sc;
// LED E RISPARMIO: pending values (shown until the snapshot catches up); page half 0 = LED, 1 = RISPARMIO
struct LedEdit { LedCfg led; int eco = 1, wifi = 44; tmu::Deadline until; } g_le;
int g_led_half = 0;
int g_adv_off = 0;

// ------------------------------------------------------------------ helpers
bool active(tmu::Deadline& d) { return d.active(millis()); }

void note(const char* txt) {
    strncpy(g_note, txt, sizeof g_note - 1);
    g_note_until.arm(millis(), 3000);
    g_note_page = g_page;
}
const char* noteFor(Page p) { return (g_note_page == p && active(g_note_until)) ? g_note : nullptr; }

// false = the request queue was full (the page shows "Comando non arrivato: riprova")
bool postReq(const Request& r) {
    if (shared::postRequest(r)) return true;
    note("Comando non arrivato: riprova");
    return false;
}
bool post(ReqType t, int32_t i = 0, double d = 0.0, uint32_t u = 0) {
    Request r;
    r.type = t;
    r.i = i;
    r.d = d;
    r.u = u;
    return postReq(r);
}

bool sameWeek(const tmc::WeekSchedule& a, const tmc::WeekSchedule& b) {
    for (uint8_t d = 0; d < 7; ++d)
        for (uint16_t t = 0; t < 1440; t += 15)
            if (a.periodAt(d, t) != b.periodAt(d, t)) return false;
    return true;
}

// "12 s fa" / "nessun dato"
void fmtAge(char* out, size_t n, uint32_t age_s) {
    if (age_s == UINT32_MAX) snprintf(out, n, "nessun dato");
    else if (age_s < 120u) snprintf(out, n, "%lu s fa", static_cast<unsigned long>(age_s));
    else if (age_s < 7200u) snprintf(out, n, "%lu min fa", static_cast<unsigned long>(age_s / 60u));
    else snprintf(out, n, "%lu ore fa", static_cast<unsigned long>(age_s / 3600u));
}

const char* ledStateIt(const char* st) {
    static const char* const kMap[][2] = {{"fault", "guasto"},     {"warning", "avviso"}, {"window", "finestra"},
                                          {"heating", "riscalda"}, {"idle", "riposo"},    {"off", "spento"}};
    for (const auto& m : kMap)
        if (!strcmp(st, m[0])) return m[1];
    return st;
}

int pidx(const char* name) {
    const int i = findParam(name);
    return i;   // names are compile-time constants of this file: always found
}

double paramValue(const Snapshot& s, int idx) {
    if (idx == g_pend_idx && active(g_pend_until)) return g_pend_val;
    return getParam(s.cfg.params, idx);
}

void fmtParam(char* out, size_t n, int idx, double v) {
    const ParamDesc& d = kParams[idx];
    if (d.type == PType::Enum || d.type == PType::Bool) {
        // unit holds "0=ECO 1=VELOCE": print the word for the current value
        char key[8];
        snprintf(key, sizeof key, "%d=", static_cast<int>(v));
        const char* p = strstr(d.unit, key);
        if (p) {
            p += strlen(key);
            size_t k = 0;
            while (p[k] && p[k] != ' ' && k + 1 < n) ++k;
            snprintf(out, n, "%.*s", static_cast<int>(k), p);
        } else {
            snprintf(out, n, "%d", static_cast<int>(v));
        }
        return;
    }
    const char* u = d.unit;
    if (!strcmp(u, "s") || !strcmp(u, "min")) {   // durations: the unit people think in
        const double s = !strcmp(u, "s") ? v : v * 60.0;
        if (s < 120.0 && !strcmp(u, "s")) snprintf(out, n, "%.0f s", s);
        else if (s < 7200.0) snprintf(out, n, std::fmod(s, 60.0) == 0.0 ? "%.0f min" : "%.1f min", s / 60.0);
        else snprintf(out, n, std::fmod(s, 3600.0) == 0.0 ? "%.0f ore" : "%.1f ore", s / 3600.0);
        return;
    }
    if (d.type == PType::F64 && (!u[0] || !strcmp(u, "1/C"))) {   // duty fractions as %
        snprintf(out, n, "%.0f %%%s", v * 100.0, u[0] ? " per grado" : "");
        return;
    }
    if (d.type == PType::F64) {
        const int dec = d.step >= 1.0 ? 0 : (d.step >= 0.1 ? 1 : (d.step >= 0.01 ? 2 : 3));
        snprintf(out, n, "%.*f %s", dec, v, !strcmp(u, "/h") ? "all'ora" : u);
    } else {
        snprintf(out, n, "%.0f %s", v, !strcmp(u, "/h") ? "all'ora" : u);
    }
}

void adjustParam(const Snapshot& s, int idx, int dir) {
    const ParamDesc& d = kParams[idx];
    double v = paramValue(s, idx);
    if (d.type == PType::Enum || d.type == PType::Bool) {
        const double maxv = d.type == PType::Bool ? 1.0 : d.max_enum;
        v += dir;
        if (v < 0) v = maxv;
        if (v > maxv) v = 0;
    } else {
        v = std::round((v + dir * d.step) / d.step) * d.step;
        if (v < 0) v = 0;
    }
    // show exactly what the controller will keep: apply the same limits locally
    tmc::ControlParams q = s.cfg.params;
    setParam(q, idx, v);
    tmc::sanitize(q);
    g_pend_val = getParam(q, idx);
    g_pend_idx = idx;
    g_pend_until.arm(millis(), 2500);
    post(ReqType::SetParam, idx, g_pend_val);
}

void adjustRow(Row& r, const Snapshot& s, const char* label, int idx) {
    r.kind = Kind::Adjust;
    snprintf(r.a, sizeof r.a, "%s", label);
    fmtParam(r.b, sizeof r.b, idx, paramValue(s, idx));
}

void buttons(Row& r, const char* left, const char* right = "", uint8_t hot = 0) {
    r.kind = Kind::Buttons;
    snprintf(r.a, sizeof r.a, "%s", left);
    snprintf(r.b, sizeof r.b, "%s", right);
    r.hot = hot;
}

// confirm-protected button: label becomes "CONFERMI?" (red) after the first tap
int key(int row, int side) { return static_cast<int>(g_page) * 100 + row * 10 + side; }
bool confirming(int k) { return g_confirm_key == k && active(g_confirm_until); }
const char* confirmLabel(int row, int side, const char* label) { return confirming(key(row, side)) ? "CONFERMI?" : label; }
uint8_t confirmHot(int row, int side) { return confirming(key(row, side)) ? static_cast<uint8_t>(side ? 8 : 4) : 0; }
// true = execute now; false = first tap, armed
bool confirmTap(int row, int side) {
    const int k = key(row, side);
    if (confirming(k)) {
        g_confirm_key = -1;
        return true;
    }
    g_confirm_key = k;
    g_confirm_until.arm(millis(), 3000);
    return false;
}

void fmtUptime(char* out, size_t n, uint64_t ms) {
    const uint32_t s = static_cast<uint32_t>(ms / 1000u);
    if (s >= 86400u) snprintf(out, n, "%lug %luh", static_cast<unsigned long>(s / 86400u), static_cast<unsigned long>((s % 86400u) / 3600u));
    else snprintf(out, n, "%luh %02lum", static_cast<unsigned long>(s / 3600u), static_cast<unsigned long>((s % 3600u) / 60u));
}

void fmtLocal(char* out, size_t n, uint32_t unix_s) {
    const time_t t = static_cast<time_t>(unix_s);
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(out, n, "%d/%m/%Y %H:%M", &lt);
}

int daysInMonth(int y, int m) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[(m - 1) % 12];
}

int wrap(int v, int lo, int hi) { return v < lo ? hi : (v > hi ? lo : v); }

// --------------------------------------------------------------- page entry
tmc::WeekSchedule simpleWeek(int day_start, int night_start) {
    tmc::WeekSchedule w;
    for (auto& d : w.day) {
        d.n = 2;
        d.slot[0] = {static_cast<uint16_t>(day_start), tmc::Period::Comfort};
        d.slot[1] = {static_cast<uint16_t>(night_start), tmc::Period::Night};
    }
    w.sanitize();
    return w;
}

void enterPage(const Snapshot& s) {
    g_confirm_key = -1;
    for (bool& v : g_shown_valid) v = false;
    if (g_page == kTime) {
        struct tm lt = {};
        if (s.time_valid) {
            const time_t t = static_cast<time_t>(s.unix_time);
            localtime_r(&t, &lt);
            g_te.Y = lt.tm_year + 1900;
            g_te.M = lt.tm_mon + 1;
            g_te.D = lt.tm_mday;
            g_te.h = lt.tm_hour;
            g_te.m = lt.tm_min;
        } else {
            // no clock: start from the firmware build date (closer than 2026-01-01)
            static const char* kMon = "JanFebMarAprMayJunJulAugSepOctNovDec";
            char mon[4] = {};
            int d = 1, y = 2026;
            if (sscanf(__DATE__, "%3s %d %d", mon, &d, &y) == 3) {
                const char* p = strstr(kMon, mon);
                g_te.M = p ? static_cast<int>((p - kMon) / 3) + 1 : 1;
                g_te.D = d;
                g_te.Y = y;
            }
            g_te.h = 12;
            g_te.m = 0;
        }
        g_te.sel = 3;   // hours: the field you usually fix
    } else if (g_page == kReturn) {
        // start from the stored return, else next Friday 18:00
        time_t t = static_cast<time_t>(s.ret.at ? s.ret.at : s.time_valid ? s.unix_time : 1798761600u);
        struct tm lt = {};
        localtime_r(&t, &lt);
        if (!s.ret.at) {
            lt.tm_mday += (5 - lt.tm_wday + 7) % 7 ? (5 - lt.tm_wday + 7) % 7 : 7;
            lt.tm_hour = 18;
            lt.tm_min = lt.tm_sec = 0;
            lt.tm_isdst = -1;
            t = mktime(&lt);
            localtime_r(&t, &lt);
        }
        g_re = ReturnEdit{lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, 0};
    } else if (g_page == kSched) {
        // read the comfort / night start of Monday; check that one simple rule describes the week
        const tmc::WeekSchedule& w = s.cfg.schedule;
        int day = -1, night = -1;
        for (int k = 0; k < w.day[0].n; ++k)
            if (w.day[0].slot[k].period == tmc::Period::Comfort && day < 0) day = w.day[0].slot[k].start_min;
        for (int k = 0; k < w.day[0].n; ++k)
            if (w.day[0].slot[k].period == tmc::Period::Night && w.day[0].slot[k].start_min > day && night < 0)
                night = w.day[0].slot[k].start_min;
        g_se.day = day >= 0 ? day : 390;
        g_se.night = night >= 0 ? night : 1350;
        const tmc::WeekSchedule simple = simpleWeek(g_se.day, g_se.night);
        g_se.uniform = true;
        for (uint8_t d = 0; d < 7 && g_se.uniform; ++d)
            for (uint16_t t = 0; t < 1440; t += 15)
                if (w.periodAt(d, t) != simple.periodAt(d, t)) { g_se.uniform = false; break; }
        g_se.touched = false;
    } else if (g_page == kScreen) {
        g_sc.until.clear();
    } else if (g_page == kLed) {
        g_le.until.clear();
    }
    g_sched_waiting = false;
    g_leave_until.clear();
}

// ------------------------------------------------------------------- pages
void buildStatus(const Snapshot& s, Row* r) {
    const tmc::Status& st = s.st;
    const tmc::FusionOut& f = st.fusion;
    for (int i = 0; i < kRows; ++i) r[i].kind = Kind::Text;
    snprintf(r[0].a, sizeof r[0].a, "T %.2f %s  stanza %.2f  CYD %.2f", f.t_c, tmc::toString(f.src), f.t_room,
             f.t_base_corr);
    snprintf(r[0].b, sizeof r[0].b, "sp %.2f u %.3f P %.3f I %.3f%s%s", st.sp, st.u, st.p, st.i, st.coast ? " cst" : "",
             st.recovering ? (st.recovery == tmc::Recovery::Efficient ? " eff" : (st.recovery == tmc::Recovery::Balanced ? " bal" : " fast")) : "");
    char nx[12] = "--";
    if (st.next_action_s != UINT32_MAX) snprintf(nx, sizeof nx, "%lus", static_cast<unsigned long>(st.next_action_s));
    snprintf(r[1].a, sizeof r[1].a, "valvola %s (%s)  prossima %s", st.valve_open ? "APERTA" : "chiusa",
             tmc::toString(st.reason), nx);
    snprintf(r[1].b, sizeof r[1].b, "blocco %lus  oggi %lu min, %lu impulsi", static_cast<unsigned long>(st.lockout_s),
             static_cast<unsigned long>(st.billed_today_s / 60u), static_cast<unsigned long>(st.pulses_today));
    snprintf(r[2].a, sizeof r[2].a, "allarmi 0x%02X%s%s%s", st.alarms, st.limp ? " LIMP" : "",
             st.boost ? " BOOST" : "", st.arrival ? " ARRIVO" : "");
    if (f.rh_room >= 0)
        snprintf(r[2].b, sizeof r[2].b, "umid. %.0f%%  rugiada %.1f C  algo %s", f.rh_room, st.dew_point_c,
                 st.algo_active == tmc::Algo::Classic ? "CLASSIC" : "PULSE");
    else snprintf(r[2].b, sizeof r[2].b, "umid. --  algo %s", st.algo_active == tmc::Algo::Classic ? "CLASSIC" : "PULSE");
    char age[16];
    fmtAge(age, sizeof age, s.node_age_s);
    if (!s.node_paired) snprintf(r[3].a, sizeof r[3].a, "nodo stanza: NON accoppiato");
    else if (s.node_age_s == UINT32_MAX) snprintf(r[3].a, sizeof r[3].a, "nodo stanza: nessun dato");
    else snprintf(r[3].a, sizeof r[3].a, "nodo stanza: %s, %d dBm", age, s.node_rssi);
    char t[24] = "NON IMPOSTATA";
    if (s.time_valid) fmtLocal(t, sizeof t, s.unix_time);
    snprintf(r[3].b, sizeof r[3].b, "ora %s (%s)", t, timeSrcName(s.time_src, true));
    char up[16];
    fmtUptime(up, sizeof up, st.uptime_ms);
    snprintf(r[4].a, sizeof r[4].a, "luce %d%% (%u)  rele %s  SD %s", s.light_pct, s.light_raw, s.relay_on ? "ON" : "off",
             s.sd_ok ? "ok" : "NO");
    snprintf(r[4].b, sizeof r[4].b, "fw %d.%d  acceso da %s  reset %s", TM_FW_MAJOR, TM_FW_MINOR, up, s.reset_reason);
}

void buildTime(const Snapshot& s, Row* r) {
    r[0].kind = Kind::Text;
    if (s.time_valid) {
        char t[24];
        fmtLocal(t, sizeof t, s.unix_time);
        snprintf(r[0].a, sizeof r[0].a, "Ora attuale: %s (%s)", t, timeSrcName(s.time_src, true));
    } else {
        snprintf(r[0].a, sizeof r[0].a, "Ora attuale: NON IMPOSTATA");
        r[0].col = kAccent;
    }
    const char* n = noteFor(kTime);
    snprintf(r[0].b, sizeof r[0].b, "%s", n ? n : "Scegli il campo con < >, cambia con - +");
    r[1].kind = Kind::Big;
    snprintf(r[1].a, sizeof r[1].a, "%02d/%02d/%04d  %02d:%02d", g_te.D, g_te.M, g_te.Y, g_te.h, g_te.m);
    static const int8_t kSel[5][2] = {{0, 2}, {3, 5}, {6, 10}, {12, 14}, {15, 17}};
    r[1].sel0 = kSel[g_te.sel][0];
    r[1].sel1 = kSel[g_te.sel][1];
    static const char* kField[5] = {"GIORNO", "MESE", "ANNO", "ORE", "MINUTI"};
    char lft[24], rgt[24];
    snprintf(lft, sizeof lft, "< %s", kField[(g_te.sel + 4) % 5]);
    snprintf(rgt, sizeof rgt, "%s >", kField[(g_te.sel + 1) % 5]);
    buttons(r[2], lft, rgt);
    buttons(r[3], "-", "+");
    buttons(r[4], "IMPOSTA QUESTA ORA", "", 1);
}

// Heating profile = the three recovery_* parameters set together.
// 0 ECO (Efficient), 1 BALANCED, 2 PERFORMANCE (Fast), -1 mixed (set by hand on AVANZATE).
int g_prof_pending = -1;
tmu::Deadline g_prof_until;
int profileOf(const Snapshot& s) {
    if (active(g_prof_until)) return g_prof_pending;
    return ::profileOf(s.cfg.params);
}
void setProfile(int k) {
    post(ReqType::SetProfile, k);
    g_prof_pending = k;
    g_prof_until.arm(millis(), 2500);
}

void buildTemps(const Snapshot& s, Row* r) {
    adjustRow(r[0], s, "Giorno (comfort)", pidx("sp_comfort"));
    adjustRow(r[1], s, "Notte", pidx("sp_night"));
    adjustRow(r[2], s, "Via / antigelo (max 12)", pidx("sp_away"));
    adjustRow(r[3], s, "ARRIVO: durata forzata", pidx("arrival_force_min"));
    r[4].kind = Kind::Adjust;   // one choice that sets the three recovery_* parameters together
    snprintf(r[4].a, sizeof r[4].a, "Profilo riscaldamento");
    static const char* kProf[4] = {"ECO (solo impulsi)", "BILANCIATO", "PRESTAZIONI", "personalizzato"};
    const int pr = profileOf(s);
    snprintf(r[4].b, sizeof r[4].b, "%s", kProf[pr < 0 ? 3 : pr]);
}

void buildSched(const Snapshot& s, Row* r) {
    r[0].kind = Kind::Adjust;
    snprintf(r[0].a, sizeof r[0].a, "Giorno (comfort) dalle");
    snprintf(r[0].b, sizeof r[0].b, "%02d:%02d", g_se.day / 60, g_se.day % 60);
    r[1].kind = Kind::Adjust;
    snprintf(r[1].a, sizeof r[1].a, "Notte dalle");
    snprintf(r[1].b, sizeof r[1].b, "%02d:%02d", g_se.night / 60, g_se.night % 60);
    adjustRow(r[2], s, "Preriscaldo mattino", pidx("preheat_min"));
    if (g_sched_waiting) {   // the control task takes the mailbox within 1 s: check that it did
        if (sameWeek(s.cfg.schedule, g_sched_sent)) {
            g_sched_waiting = false;
            g_se.uniform = true;
            note("Orario salvato per tutti i giorni");
        } else if (!active(g_sched_wait)) {
            g_sched_waiting = false;
            g_se.touched = true;
            note("Orario NON salvato: riprova APPLICA");
        }
    }
    r[3].kind = Kind::Text;
    const char* n = noteFor(kSched);
    if (n) {
        snprintf(r[3].a, sizeof r[3].a, "%s", n);
        r[3].col = kAccent;
    } else if (g_sched_waiting) {
        snprintf(r[3].a, sizeof r[3].a, "Salvo l'orario...");
    } else if (g_se.touched) {
        snprintf(r[3].a, sizeof r[3].a, "Modifiche NON salvate: premi APPLICA");
        r[3].col = kAccent;
    } else if (g_se.uniform) {
        snprintf(r[3].a, sizeof r[3].a, "Orario uguale tutti i giorni");
    } else {
        snprintf(r[3].a, sizeof r[3].a, "Adesso: giorni diversi (fatti da console)");
        r[3].col = kAccent;
    }
    snprintf(r[3].b, sizeof r[3].b, "APPLICA scrive questo orario lun-dom");
    buttons(r[4], "APPLICA A TUTTI I GIORNI", "", g_se.touched ? 1 : 0);
}

void buildSensors(const Snapshot& s, Row* r) {
    const tmc::FusionOut& f = s.st.fusion;
    r[0].kind = r[1].kind = r[4].kind = Kind::Text;
    if (!s.node_paired) {
        snprintf(r[0].a, sizeof r[0].a, "Stanza: sensore NON accoppiato");
        r[0].col = kAccent;
    } else if (f.room_ok) {
        if (f.rh_room >= 0) snprintf(r[0].a, sizeof r[0].a, "Stanza: %.2f C  umid. %.0f%%", f.t_room, f.rh_room);
        else snprintf(r[0].a, sizeof r[0].a, "Stanza: %.2f C", f.t_room);
    } else {
        snprintf(r[0].a, sizeof r[0].a, "Stanza: NON risponde");
        r[0].col = kAccent;
    }
    char age[16];
    fmtAge(age, sizeof age, s.node_age_s);
    if (s.node_age_s == UINT32_MAX) snprintf(r[0].b, sizeof r[0].b, "nessun dato, fonte %s", tmc::toString(f.src));
    else snprintf(r[0].b, sizeof r[0].b, "dato %s, %d dBm, fonte %s", age, s.node_rssi, tmc::toString(f.src));
    if (s.ds18b20_present)
        snprintf(r[1].a, sizeof r[1].a, "CYD: %.2f C, corretta %.2f (%+.2f)", f.t_base_raw, f.t_base_corr, -f.offset);
    else snprintf(r[1].a, sizeof r[1].a, "CYD: sonda DS18B20 assente");
    snprintf(r[1].b, sizeof r[1].b, "correzione: %.1f h di dati (%s)", f.offset_learned_s / 3600.0,
             f.offset_ready ? "in uso" : "non in uso");
    buttons(r[2], s.pairing_open ? "IN ASCOLTO" : "ACCOPPIA",
            radio_base::commandPending() ? "IN ATTESA..." : "IDENTIFICA",
            static_cast<uint8_t>((s.pairing_open ? 1 : 0) | (radio_base::commandPending() ? 2 : 0)));
    buttons(r[3], confirmLabel(3, 0, "DIMENTICA"), confirmLabel(3, 1, "AZZERA CORR."),
            static_cast<uint8_t>(confirmHot(3, 0) | confirmHot(3, 1)));
    const char* n = noteFor(kSensors);
    snprintf(r[4].a, sizeof r[4].a, "%s", n ? n : "Accoppia: premi, poi accendi il sensore");
    snprintf(r[4].b, sizeof r[4].b, "entro 60 s. Il primo sensore e' la stanza.");
}

ScreenEdit screenValues(const Snapshot& s) {
    if (active(g_sc.until)) return g_sc;
    ScreenEdit e;
    e.timeout = s.cfg.screen_timeout_s;
    e.bmax = s.cfg.brightness;
    e.bmin = s.cfg.brightness_min;
    e.autob = s.cfg.auto_brightness;
    return e;
}

void buildScreen(const Snapshot& s, Row* r) {
    const ScreenEdit e = screenValues(s);
    r[0].kind = r[1].kind = r[2].kind = Kind::Adjust;
    snprintf(r[0].a, sizeof r[0].a, "Spegnimento schermo dopo");
    snprintf(r[0].b, sizeof r[0].b, "%d s", e.timeout);
    snprintf(r[1].a, sizeof r[1].a, "Luminosita massima");
    snprintf(r[1].b, sizeof r[1].b, "%d / 255", e.bmax);
    snprintf(r[2].a, sizeof r[2].a, "Luminosita al buio (auto)");
    snprintf(r[2].b, sizeof r[2].b, "%d / 255", e.bmin);
    buttons(r[3], e.autob ? "LUMINOSITA AUTOMATICA: SI" : "LUMINOSITA AUTOMATICA: NO", "", e.autob ? 1 : 0);
    r[4].kind = Kind::Text;
    if (light::pct() >= 0)
        snprintf(r[4].a, sizeof r[4].a, "Luce ambiente %d%% (lettura %u)", light::pct(), light::raw());
    else snprintf(r[4].a, sizeof r[4].a, "Luce ambiente: impara la scala (%u)", light::raw());
    snprintf(r[4].b, sizeof r[4].b, "scala %u (luce) - %u (buio)", light::rangeBright(), light::rangeDark());
}

void buildAdvanced(const Snapshot& s, Row* r) {
    for (int i = 0; i < 4; ++i) {
        const int idx = g_adv_off + i;
        if (idx < kParamCount) adjustRow(r[i], s, kParams[idx].label, idx);
        else r[i].kind = Kind::Empty;
    }
    char rgt[32];
    const int last = g_adv_off + 4 < kParamCount ? g_adv_off + 4 : kParamCount;
    snprintf(rgt, sizeof rgt, "%d-%d/%d >", g_adv_off + 1, last, kParamCount);
    buttons(r[4], "< PREC", rgt);
}

// Bench simulation (sim.h): a model room driven by the real relay, for long tests on the bench.
void buildSim(const Snapshot& s, Row* r) {
    const SimView& v = s.sim;
    const char* n = noteFor(kSim);
    r[0].kind = r[1].kind = Kind::Text;
    if (v.active) {
        char up[16];
        fmtUptime(up, sizeof up, static_cast<uint64_t>(v.elapsed_s) * 1000u);
        snprintf(r[0].a, sizeof r[0].a, "Attiva da %s  ambiente %s", up,
                 v.fallback ? "REALE->SINT." : (v.ambient == SimAmbient::Real ? "REALE" : "SINTETICO"));
        if (n) snprintf(r[0].b, sizeof r[0].b, "%s", n);
        else snprintf(r[0].b, sizeof r[0].b, "stanza %.2f  sensore %.2f  fuori %.1f C", static_cast<double>(v.air_c),
                      static_cast<double>(v.sensor_c), static_cast<double>(v.out_c));
        snprintf(r[1].a, sizeof r[1].a, "radiatori %.0f C  %.1f kW  valvola %s", static_cast<double>(v.return_c),
                 v.power_w / 1000.0, v.valve_open ? "APERTA" : "chiusa");
        snprintf(r[1].b, sizeof r[1].b, "aperta %lu min  calore %.1f kWh  muri %.1f C",
                 static_cast<unsigned long>(v.open_s / 60u), static_cast<double>(v.heat_kwh), static_cast<double>(v.mass_c));
        r[1].col = v.valve_open ? kAccent : kFg;
    } else {
        snprintf(r[0].a, sizeof r[0].a, "Stanza finta per i test: il rele lavora davvero");
        if (n) snprintf(r[0].b, sizeof r[0].b, "%s", n);
        else snprintf(r[0].b, sizeof r[0].b, "Dati appresi e registri veri restano intatti");
        if (v.real_ok) snprintf(r[1].a, sizeof r[1].a, "Stanza vera ora: %.1f C", static_cast<double>(v.real_c));
        else snprintf(r[1].a, sizeof r[1].a, "Stanza vera: nessun dato (ambiente sintetico)");
        snprintf(r[1].b, sizeof r[1].b, "Valvola collegata = riscaldamento e costo veri!");
        r[1].col = kAccent;
    }
    r[2].kind = Kind::Adjust;
    snprintf(r[2].a, sizeof r[2].a, "REALE: fuori = stanza vera");
    snprintf(r[2].b, sizeof r[2].b, "%+.0f C", static_cast<double>(v.offset_k));
    if (v.active)
        buttons(r[3], "AMB. REALE", "SINTETICO", static_cast<uint8_t>(v.ambient == SimAmbient::Real ? 1 : 2));
    else buttons(r[3], "AVVIA REALE", "AVVIA SINT.");
    if (v.active) {
        buttons(r[4], confirmLabel(4, 0, "FERMA SIMULAZIONE"), "", confirmHot(4, 0));
    } else {
        r[4].kind = Kind::Text;
        snprintf(r[4].a, sizeof r[4].a, "SINT.: fuori finto -2 C +-5, minimo alle 3");
        snprintf(r[4].b, sizeof r[4].b, "Parte dalla stanza vera (o 20 C)");
    }
}

LedEdit ledValues(const Snapshot& s) {
    if (active(g_le.until)) return g_le;
    LedEdit e;
    e.led = s.cfg.led;
    e.eco = s.cfg.eco_cpu;
    e.wifi = s.cfg.wifi_tx_qdbm;
    return e;
}

// Status LED on the back of the CYD (led.h) and power saving (CPU clock with the screen off, Wi-Fi power).
void buildLed(const Snapshot& s, Row* r) {
    const LedEdit e = ledValues(s);
    if (g_led_half == 0) {
        buttons(r[0], e.led.enabled ? "LED: ACCESO" : "LED: SPENTO", e.led.idle ? "A RIPOSO: RESPIRA" : "A RIPOSO: BUIO",
                static_cast<uint8_t>((e.led.enabled ? 1 : 0) | (e.led.idle ? 2 : 0)));
        r[1].kind = r[2].kind = r[3].kind = Kind::Adjust;
        snprintf(r[1].a, sizeof r[1].a, "Luminosita LED");
        snprintf(r[1].b, sizeof r[1].b, "%d / 255", e.led.bright);
        snprintf(r[2].a, sizeof r[2].a, "Battito: uno ogni");
        snprintf(r[2].b, sizeof r[2].b, "%.1f s", e.led.period_ms / 1000.0);
        snprintf(r[3].a, sizeof r[3].a, "Durata del battito");
        snprintf(r[3].b, sizeof r[3].b, "%.2f s", e.led.pulse_ms / 1000.0);
    } else {
        buttons(r[0], e.led.night_dim ? "AL BUIO: 1/4" : "AL BUIO: PIENO", e.eco ? "CPU LENTA: SI" : "CPU LENTA: NO",
                static_cast<uint8_t>((e.led.night_dim ? 1 : 0) | (e.eco ? 2 : 0)));
        r[1].kind = Kind::Adjust;
        snprintf(r[1].a, sizeof r[1].a, "Potenza Wi-Fi");
        snprintf(r[1].b, sizeof r[1].b, "%.1f dBm", e.wifi / 4.0);
        r[2].kind = r[3].kind = Kind::Text;
        const char* n = noteFor(kLed);
        snprintf(r[2].a, sizeof r[2].a, "CPU lenta: 80 MHz a schermo spento");
        snprintf(r[2].b, sizeof r[2].b, "%s", n ? n : "Wi-Fi piu basso: meno caldo, meno portata");
        snprintf(r[3].a, sizeof r[3].a, "Adesso: chip %.0f C, CPU %u MHz, LED %s", static_cast<double>(s.chip_c), s.cpu_mhz,
                 ledStateIt(led::stateName()));
        snprintf(r[3].b, sizeof r[3].b, "AL BUIO: LED a 1/4 se la stanza e' buia");
    }
    buttons(r[4], "LED", "RISPARMIO", static_cast<uint8_t>(g_led_half == 0 ? 1 : 2));
}

// Room node line for SISTEMA: firmware, battery or mains, sensor errors, RTC.
void nodeRows(const Snapshot& s, Row& r) {
    r.kind = Kind::Text;
    const radio_base::NodeInfo& nd = s.node;
    if (!s.node_paired) {
        snprintf(r.a, sizeof r.a, "Sensore stanza: NON accoppiato");
        snprintf(r.b, sizeof r.b, "SENSORI > ACCOPPIA");
        r.col = kAccent;
        return;
    }
    if (!nd.valid) {
        snprintf(r.a, sizeof r.a, "Sensore stanza: nessun dato");
        snprintf(r.b, sizeof r.b, "fw, batteria ed errori dopo il primo invio");
        return;
    }
    char bat[32];
    if (nd.battery_mv == 0) snprintf(bat, sizeof bat, "alimentato da rete");
    else if (nd.battery_pct >= 0) snprintf(bat, sizeof bat, "batteria %d%% (%.2f V)", nd.battery_pct, nd.battery_mv / 1000.0);
    else snprintf(bat, sizeof bat, "batteria %.2f V", nd.battery_mv / 1000.0);
    snprintf(r.a, sizeof r.a, "Sensore: fw %u.%u, %s%s", nd.fw_major, nd.fw_minor, bat, nd.low_battery ? " SCARICA" : "");
    snprintf(r.b, sizeof r.b, "letture fallite %u di fila, %u in tutto  RTC %s", nd.err_streak, nd.err_total,
             nd.has_rtc ? "si" : "no");
    if (nd.low_battery || nd.sensor_error) r.col = kAccent;
}

void buildSystem(const Snapshot& s, Row* r) {
    char up[16];
    fmtUptime(up, sizeof up, s.st.uptime_ms);
    r[0].kind = r[1].kind = Kind::Text;
    snprintf(r[0].a, sizeof r[0].a, "fw %d.%d  acceso da %s  reset %s", TM_FW_MAJOR, TM_FW_MINOR, up, s.reset_reason);
    const char* n = noteFor(kSystem);
    if (n) {
        snprintf(r[0].b, sizeof r[0].b, "%s", n);
    } else {
        snprintf(r[0].b, sizeof r[0].b, "SD %s  log persi %lu  memoria %lu kB", s.sd_ok ? "ok" : "NO",
                 static_cast<unsigned long>(logger::dropped()), static_cast<unsigned long>(ESP.getFreeHeap() / 1024u));
    }
    snprintf(r[1].a, sizeof r[1].a, "Chip ESP32 %.0f C  CPU %u MHz  LED %s", static_cast<double>(s.chip_c), s.cpu_mhz,
             ledStateIt(led::stateName()));
    snprintf(r[1].b, sizeof r[1].b, "Wi-Fi %.1f dBm  CPU lenta a schermo spento: %s", s.cfg.wifi_tx_qdbm / 4.0,
             s.cfg.eco_cpu ? "si" : "no");
    if (s.chip_c >= 70.0f) r[1].col = kAccent;
    nodeRows(s, r[2]);
    // forced heating: one button, it reads FERMA while a forced hour (or ARRIVO) runs
    char lft[24];
    if (s.st.boost) snprintf(lft, sizeof lft, "FERMA (%lu')", static_cast<unsigned long>((s.st.boost_left_s + 59) / 60));
    else if (s.st.arrival) snprintf(lft, sizeof lft, "FERMA ARRIVO");
    else snprintf(lft, sizeof lft, "RISCALDA 1 ORA");
    buttons(r[3], lft, confirmLabel(3, 1, "SPENTO (OFF)"),
            static_cast<uint8_t>((s.st.boost || s.st.arrival ? 1 : 0) | (s.mode == tmc::Mode::Off ? 2 : 0) | confirmHot(3, 1)));
    buttons(r[4], "SALVA ADESSO", confirmLabel(4, 1, "RIAVVIA"), confirmHot(4, 1));
}

// Firmware updates (base from the phone, room node from the SD card) and the resets.
void buildMaint(const Snapshot& s, Row* r) {
    r[0].kind = r[2].kind = Kind::Text;
    if (s.node.valid)
        snprintf(r[0].a, sizeof r[0].a, "fw base %d.%d, sensore %u.%u  giornata tipo %d/48", TM_FW_MAJOR, TM_FW_MINOR,
                 s.node.fw_major, s.node.fw_minor, s.st.profile_slots);
    else
        snprintf(r[0].a, sizeof r[0].a, "fw base %d.%d, sensore ?  giornata tipo %d/48", TM_FW_MAJOR, TM_FW_MINOR,
                 s.st.profile_slots);
    const uint32_t left = web::updateWindowLeftS();
    const char* n = noteFor(kMaint);
    if (n) {   // feedback on top (orange), the versions below
        snprintf(r[0].b, sizeof r[0].b, "%s", r[0].a);
        snprintf(r[0].a, sizeof r[0].a, "%s", n);
        r[0].col = kAccent;
    } else if (left) {
        snprintf(r[0].b, sizeof r[0].b, "Aggiornamento aperto ancora %lu min", static_cast<unsigned long>((left + 59) / 60));
    } else {
        snprintf(r[0].b, sizeof r[0].b, "BASE: file dal telefono, pagina 192.168.4.1");
    }
    char ota[24];
    if (left) snprintf(ota, sizeof ota, "BASE: APERTO %lu'", static_cast<unsigned long>((left + 59) / 60));
    else snprintf(ota, sizeof ota, "AGGIORNA BASE");
    buttons(r[1], ota, confirmLabel(1, 1, "AGGIORNA SENSORE"), static_cast<uint8_t>((left ? 1 : 0) | confirmHot(1, 1)));
    snprintf(r[2].a, sizeof r[2].a, "SENSORE: copia /fw/<nome>.bin sulla scheda SD");
    snprintf(r[2].b, sizeof r[2].b, "(es. node_sht4x.bin); si aggiorna entro 1 minuto");
    buttons(r[3], confirmLabel(3, 0, "AZZERA APPRESO"), confirmLabel(3, 1, "AZZERA GIORNATA TIPO"),
            static_cast<uint8_t>(confirmHot(3, 0) | confirmHot(3, 1)));
    buttons(r[4], confirmLabel(4, 0, "AZZERA TUTTO (FABBRICA)"), "", confirmHot(4, 0));
}

time_t returnTime() {
    struct tm lt = {};
    lt.tm_year = g_re.Y - 1900;
    lt.tm_mon = g_re.M - 1;
    lt.tm_mday = g_re.D;
    lt.tm_hour = g_re.h;
    lt.tm_isdst = -1;
    return mktime(&lt);
}

// Planned return: the house stays on VIA and starts warming up in time, also without internet.
void buildReturn(const Snapshot& s, Row* r) {
    char d[24];
    r[0].kind = Kind::Text;
    const char* n = noteFor(kReturn);
    if (!s.time_valid) {
        snprintf(r[0].a, sizeof r[0].a, "Prima imposta DATA E ORA");
        r[0].col = kAccent;
    } else if (s.ret.at) {
        fmtReturn(d, sizeof d, s.ret.at);
        snprintf(r[0].a, sizeof r[0].a, "Ritorno: %s", d);
        r[0].col = kAccent;
    } else {
        snprintf(r[0].a, sizeof r[0].a, "Nessun ritorno programmato");
    }
    if (n) snprintf(r[0].b, sizeof r[0].b, "%s", n);
    else if (s.ret.started) snprintf(r[0].b, sizeof r[0].b, "Sto gia scaldando per il ritorno");
    else snprintf(r[0].b, sizeof r[0].b, "Resta su VIA, scalda da %u ore prima", s.ret.lead_h);
    r[1].kind = Kind::Big;
    static const char* const kDay[] = {"dom", "lun", "mar", "mer", "gio", "ven", "sab"};
    const time_t t = returnTime();
    struct tm lt = {};
    localtime_r(&t, &lt);
    snprintf(r[1].a, sizeof r[1].a, "%s %02d/%02d  %02d:00", kDay[lt.tm_wday], g_re.D, g_re.M, g_re.h);
    r[1].sel0 = g_re.sel ? 11 : 0;
    r[1].sel1 = g_re.sel ? 13 : 9;
    buttons(r[2], "GIORNO", "ORA", static_cast<uint8_t>(g_re.sel ? 2 : 1));
    buttons(r[3], "-", "+");
    buttons(r[4], "VIA FINO A QUI", s.ret.at ? "ANNULLA RITORNO" : "", 1);
}

// Remote access: on/off and what is going on; names and passwords only on the web page.
void buildNet(const Snapshot&, Row* r) {
    const net::Shown c = net::shown();
    const net::View v = net::view();
    r[0].kind = r[1].kind = r[2].kind = r[3].kind = Kind::Text;
    const char* n = noteFor(kNet);
    if (n) snprintf(r[0].a, sizeof r[0].a, "%s", n);
    else net::stateIt(v, r[0].a, sizeof r[0].a);
    r[0].col = v.state == net::State::Online ? kFg : kAccent;
    if (v.state == net::State::Online)
        snprintf(r[0].b, sizeof r[0].b, "da %lu min, registro inviato %lu kB", static_cast<unsigned long>(v.online_s / 60),
                 static_cast<unsigned long>(v.sent_kb));
    else snprintf(r[0].b, sizeof r[0].b, "Il termostato funziona anche senza");
    if (v.ssid[0]) snprintf(r[1].a, sizeof r[1].a, "Wi-Fi %.20s  %d dBm", v.ssid, v.rssi);
    else snprintf(r[1].a, sizeof r[1].a, "Wi-Fi di casa: %.24s", c.ssid[0][0] ? c.ssid[0] : "non impostato");
    snprintf(r[1].b, sizeof r[1].b, "canale %u", radio_base::channel());
    snprintf(r[2].a, sizeof r[2].a, "Server: %.34s", c.host[0] ? c.host : "non impostato");
    snprintf(r[2].b, sizeof r[2].b, "%.46s", v.last_error);
    snprintf(r[3].a, sizeof r[3].a, "Nomi e password: dal telefono,");
    snprintf(r[3].b, sizeof r[3].b, "pagina 192.168.4.1 > Impostazioni > Rete");
    buttons(r[4], c.enabled && v.state != net::State::Held ? "SPEGNI RETE" : "ACCENDI RETE", "",
            static_cast<uint8_t>(c.enabled && v.state != net::State::Held ? 0 : 1));
}

void build(const Snapshot& s, Row* r) {
    switch (g_page) {
        case kStatus: buildStatus(s, r); break;
        case kTime: buildTime(s, r); break;
        case kTemps: buildTemps(s, r); break;
        case kSched: buildSched(s, r); break;
        case kSensors: buildSensors(s, r); break;
        case kScreen: buildScreen(s, r); break;
        case kLed: buildLed(s, r); break;
        case kAdvanced: buildAdvanced(s, r); break;
        case kSim: buildSim(s, r); break;
        case kSystem: buildSystem(s, r); break;
        case kMaint: buildMaint(s, r); break;
        case kReturn: buildReturn(s, r); break;
        case kNet: buildNet(s, r); break;
        default: break;
    }
}

// ----------------------------------------------------------------- actions
void postScreen(const ScreenEdit& e) {
    Request q;
    q.type = ReqType::SetScreen;
    q.i = e.timeout;
    q.v[0] = static_cast<int16_t>(e.bmax);
    q.v[1] = static_cast<int16_t>(e.bmin);
    q.v[2] = static_cast<int16_t>(e.autob);
    postReq(q);
}

// LED: every field (all already in range). Power: only the field that changed (-1 = keep).
bool postLed(const LedEdit& e) {
    Request q;
    q.type = ReqType::SetLed;
    q.v[0] = e.led.enabled;
    q.v[1] = e.led.bright;
    q.v[2] = static_cast<int16_t>(e.led.period_ms);
    q.v[3] = static_cast<int16_t>(e.led.pulse_ms);
    q.v[4] = e.led.idle;
    q.v[5] = e.led.night_dim;
    return postReq(q);
}
bool postPower(int eco, int wifi_qdbm) {
    Request q;
    q.type = ReqType::SetPower;
    q.v[0] = static_cast<int16_t>(eco);
    q.v[1] = static_cast<int16_t>(wifi_qdbm);
    return postReq(q);
}

int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

void act(int row, int code, bool repeat, const Snapshot& s) {
    const bool adj = code == kMinus || code == kPlus;
    if (repeat && !adj && !((g_page == kTime || g_page == kReturn) && row == 3)) return;   // only -/+ auto-repeat
    switch (g_page) {
        case kTime:
            if (row == 2) g_te.sel = (g_te.sel + (code == kLeft ? 4 : 1)) % 5;
            if (row == 3) {
                const int d = code == kLeft ? -1 : 1;
                switch (g_te.sel) {
                    case 0: g_te.D = wrap(g_te.D + d, 1, daysInMonth(g_te.Y, g_te.M)); break;
                    case 1: g_te.M = wrap(g_te.M + d, 1, 12); break;
                    case 2: g_te.Y = g_te.Y + d < 2025 ? 2025 : (g_te.Y + d > 2099 ? 2099 : g_te.Y + d); break;
                    case 3: g_te.h = wrap(g_te.h + d, 0, 23); break;
                    case 4: g_te.m = wrap(g_te.m + d, 0, 59); break;
                }
                if (g_te.D > daysInMonth(g_te.Y, g_te.M)) g_te.D = daysInMonth(g_te.Y, g_te.M);
            }
            if (row == 4) {
                struct tm lt = {};
                lt.tm_year = g_te.Y - 1900;
                lt.tm_mon = g_te.M - 1;
                lt.tm_mday = g_te.D;
                lt.tm_hour = g_te.h;
                lt.tm_min = g_te.m;
                lt.tm_isdst = -1;   // Europe/Rome rules decide CET / CEST
                const time_t t = mktime(&lt);
                if (t > 0 && tmu::plausibleUnix(static_cast<uint32_t>(t))) {
                    post(ReqType::SetTime, 0, 0.0, static_cast<uint32_t>(t));
                    note("Ora impostata!");
                } else {
                    note("Data non valida");
                }
            }
            break;
        case kTemps: {
            static const char* const kNames[4] = {"sp_comfort", "sp_night", "sp_away", "arrival_force_min"};
            if (adj && row == 4) {
                int k = profileOf(s);
                k = k < 0 ? 1 : (k + (code > 0 ? 1 : 2)) % 3;
                setProfile(k);
            } else if (adj) {
                adjustParam(s, pidx(kNames[row]), code);
            }
            break;
        }
        case kSched:
            if (row == 0 && adj) { g_se.day = wrap(g_se.day + 15 * code, 0, 1425); g_se.touched = true; }
            if (row == 1 && adj) { g_se.night = wrap(g_se.night + 15 * code, 0, 1425); g_se.touched = true; }
            if (row == 2 && adj) adjustParam(s, pidx("preheat_min"), code);
            if (row == 4) {
                if (g_se.day == g_se.night) { note("Giorno e notte alla stessa ora?"); break; }
                g_sched_sent = simpleWeek(g_se.day, g_se.night);
                shared::postSchedule(g_sched_sent);   // mailbox: confirmed when the snapshot shows it
                g_sched_waiting = true;
                g_sched_wait.arm(millis(), 4000);
                g_se.touched = false;
            }
            break;
        case kSensors:
            if (row == 2 && code == kLeft) radio_base::openPairing();
            if (row == 2 && code == kRight)
                note(radio_base::sendCommand(tmp::kCmdIdentify) ? "Il sensore lampeggia entro 30 s"
                                                                 : "Nessun sensore accoppiato");
            if (row == 3 && code == kLeft && confirmTap(3, 0)) { radio_base::forgetAll(); note("Sensori dimenticati"); }
            if (row == 3 && code == kRight && confirmTap(3, 1) && post(ReqType::ResetLearning, 2)) note("Correzione CYD azzerata");
            break;
        case kScreen: {
            ScreenEdit e = screenValues(s);
            if (row == 0 && adj) e.timeout = e.timeout + 5 * code < 10 ? 10 : (e.timeout + 5 * code > 255 ? 255 : e.timeout + 5 * code);
            if (row == 1 && adj) e.bmax = e.bmax + 10 * code < 10 ? 10 : (e.bmax + 10 * code > 255 ? 255 : e.bmax + 10 * code);
            if (row == 2 && adj) e.bmin = e.bmin + 2 * code < 1 ? 1 : (e.bmin + 2 * code > 255 ? 255 : e.bmin + 2 * code);
            if (row == 3) e.autob = e.autob ? 0 : 1;
            if (e.bmin > e.bmax) e.bmin = e.bmax;
            e.until.arm(millis(), 2500);
            g_sc = e;
            postScreen(e);
            break;
        }
        case kLed: {
            LedEdit e = ledValues(s);
            bool led = false, power = false;
            int eco = -1, wifi = -1;
            if (row == 4 && !adj) { g_led_half = code == kLeft ? 0 : 1; break; }
            if (g_led_half == 0) {
                if (row == 0 && code == kLeft) { e.led.enabled = e.led.enabled ? 0 : 1; led = true; }
                if (row == 0 && code == kRight) { e.led.idle = e.led.idle ? 0 : 1; led = true; }
                if (row == 1 && adj) { e.led.bright = static_cast<uint8_t>(clampi(e.led.bright + 10 * code, 5, 255)); led = true; }
                if (row == 2 && adj) { e.led.period_ms = static_cast<uint16_t>(clampi(e.led.period_ms + 200 * code, 400, 10000)); led = true; }
                if (row == 3 && adj) { e.led.pulse_ms = static_cast<uint16_t>(clampi(e.led.pulse_ms + 50 * code, 100, 10000)); led = true; }
                if (e.led.pulse_ms > e.led.period_ms) e.led.pulse_ms = e.led.period_ms;   // same rule as the control task
            } else {
                if (row == 0 && code == kLeft) { e.led.night_dim = e.led.night_dim ? 0 : 1; led = true; }
                if (row == 0 && code == kRight) { e.eco = e.eco ? 0 : 1; eco = e.eco; power = true; }
                if (row == 1 && adj) { e.wifi = clampi(e.wifi + 4 * code, 8, 78); wifi = e.wifi; power = true; }
            }
            if (!led && !power) break;
            e.until.arm(millis(), 2500);
            g_le = e;
            if ((led && !postLed(e)) || (power && !postPower(eco, wifi))) g_le.until.clear();
            break;
        }
        case kAdvanced:
            if (row < 4 && adj && g_adv_off + row < kParamCount) adjustParam(s, g_adv_off + row, code);
            if (row == 4 && code == kLeft) g_adv_off = g_adv_off >= 4 ? g_adv_off - 4 : ((kParamCount - 1) / 4) * 4;
            if (row == 4 && code == kRight) g_adv_off = g_adv_off + 4 < kParamCount ? g_adv_off + 4 : 0;
            break;
        case kSim:
            if (row == 2 && adj) post(ReqType::Sim, static_cast<int32_t>(SimCmd::Offset), s.sim.offset_k + code);
            if (row == 3 && !adj) {
                const bool left = code == kLeft;
                if (s.sim.active) {
                    post(ReqType::Sim, static_cast<int32_t>(left ? SimCmd::AmbientReal : SimCmd::AmbientSynthetic));
                } else {
                    post(ReqType::Sim, static_cast<int32_t>(left ? SimCmd::StartReal : SimCmd::StartSynthetic), NAN);
                    note("Simulazione avviata");
                }
            }
            if (row == 4 && s.sim.active && code == kLeft && confirmTap(4, 0)) {
                post(ReqType::Sim, static_cast<int32_t>(SimCmd::Stop));
                note("Simulazione fermata");
            }
            break;
        case kSystem:
            if (row == 3 && code == kLeft) {
                if (s.st.boost || s.st.arrival) { if (post(ReqType::StopBoost)) note("Riscaldamento forzato fermato"); }
                else if (post(ReqType::StartBoost, 60)) note("Valvola aperta per 1 ora (dopo la pausa)");
            }
            if (row == 3 && code == kRight && s.mode != tmc::Mode::Off && confirmTap(3, 1) &&
                post(ReqType::SetMode, static_cast<int32_t>(tmc::Mode::Off)))
                note("Spento: AUTO su Home per riaccendere");
            if (row == 4 && code == kLeft && post(ReqType::SaveNow)) note("Salvato");
            if (row == 4 && code == kRight && confirmTap(4, 1)) post(ReqType::Reboot);
            break;
        case kMaint:
            if (row == 1 && code == kLeft) {
                if (web::updateWindowLeftS()) { web::allowUpdate(0); note("Aggiornamento chiuso"); }
                else { web::allowUpdate(10); note("Base: carica il file dal telefono, 10 min"); }
            }
            if (row == 1 && code == kRight && confirmTap(1, 1)) {
                if (!s.sd_ok) {
                    note("Manca la scheda SD con il file");
                } else if (radio_base::sendCommand(tmp::kCmdOta)) {
                    web::allowUpdate(10);   // the node downloads /fw/<image>.bin from the base
                    note("Sensore: si aggiorna al prossimo invio");
                } else {
                    note("Nessun sensore accoppiato");
                }
            }
            if (row == 3 && code == kLeft && confirmTap(3, 0) && post(ReqType::ResetLearning, 3)) note("Appreso azzerato (calore, CYD)");
            if (row == 3 && code == kRight && confirmTap(3, 1) && post(ReqType::ResetLearning, 4)) note("Giornata tipo azzerata");
            if (row == 4 && code == kLeft && confirmTap(4, 0)) post(ReqType::FactoryReset);
            break;
        case kReturn:
            if (row == 2) g_re.sel = code == kRight ? 1 : 0;
            if (row == 3) {
                if (g_re.sel) {
                    g_re.h = wrap(g_re.h + (code == kLeft ? -1 : 1), 0, 23);
                } else {
                    g_re.D += code == kLeft ? -1 : 1;   // mktime rolls over months and years
                    const time_t t = returnTime();
                    struct tm lt = {};
                    localtime_r(&t, &lt);
                    g_re.Y = lt.tm_year + 1900;
                    g_re.M = lt.tm_mon + 1;
                    g_re.D = lt.tm_mday;
                }
            }
            if (row == 4 && code == kLeft) {
                const time_t t = returnTime();
                if (!s.time_valid) note("Prima imposta DATA E ORA");
                else if (t <= static_cast<time_t>(s.unix_time)) note("Scegli una data futura");
                else if (post(ReqType::SetReturn, 0, 1.0, static_cast<uint32_t>(t))) note("Fatto: buon viaggio!");
            }
            if (row == 4 && code == kRight && post(ReqType::CancelReturn)) note("Ritorno annullato");
            break;
        case kNet:
            if (row == 4) {
                const bool on = net::shown().enabled && net::view().state != net::State::Held;
                note(net::setEnabled(!on) ? (on ? "Rete spenta" : "Rete accesa") : "Non salvato: riprova");
            }
            break;
        default: break;
    }
}

// ----------------------------------------------------------------- drawing
void button(int x, int y, int w, int h, const char* label, uint16_t bg) {
    L->fillRoundRect(x, y, w, h, 6, bg);
    L->setFont(&fonts::FreeSansBold9pt7b);
    L->setTextColor(kFg);
    L->setTextDatum(lgfx::middle_center);
    const int cx = x + w / 2, cy = y + h / 2;
    if (!strcmp(label, "-") || !strcmp(label, "+")) {   // bars: font glyphs sit off-centre
        L->fillRect(cx - 10, cy - 2, 20, 4, kFg);
        if (label[0] == '+') L->fillRect(cx - 2, cy - 10, 4, 20, kFg);
    } else if (L->textWidth(label) <= w - 8) {
        L->drawString(label, cx, cy + 1);
    } else {
        // long label: regular font, on two lines (split at the space nearest the middle) if still too wide
        L->setFont(&fonts::FreeSans9pt7b);
        const char* split = nullptr;
        const int len = static_cast<int>(strlen(label));
        for (const char* p = strchr(label, ' '); p; p = strchr(p + 1, ' '))
            if (!split || std::abs((p - label) - len / 2) < std::abs((split - label) - len / 2)) split = p;
        if (L->textWidth(label) <= w - 8 || !split || h < 34) {
            L->drawString(label, cx, cy + 1);
        } else {
            char l1[40];
            snprintf(l1, sizeof l1, "%.*s", static_cast<int>(split - label), label);
            L->drawString(l1, cx, cy - 7);
            L->drawString(split + 1, cx, cy + 9);
        }
    }
    L->setTextDatum(lgfx::top_left);
}

void drawHeader(const Snapshot&) {
    L->fillRect(0, 0, 320, 34, kHead);
    button(0, 0, 44, 32, "<", kBtn);
    button(230, 0, 44, 32, ">", kBtn);
    button(276, 0, 44, 32, "X", kAlarm);
    // title + page number between < and > (182 px); long titles drop the number
    char t[32];
    snprintf(t, sizeof t, "%s  %d/%d", kTitles[g_page], g_page + 1, kPages);
    L->setFont(&fonts::FreeSansBold9pt7b);
    if (L->textWidth(t) > 180) snprintf(t, sizeof t, "%s", kTitles[g_page]);
    if (L->textWidth(t) > 180) L->setFont(&fonts::FreeSans9pt7b);
    L->setTextColor(kFg);
    L->setTextDatum(lgfx::middle_center);
    L->drawString(t, 137, 17);
    L->setTextDatum(lgfx::top_left);
}

bool same(const Row& a, const Row& b) {
    return a.kind == b.kind && !strcmp(a.a, b.a) && !strcmp(a.b, b.b) && a.hot == b.hot && a.sel0 == b.sel0 &&
           a.sel1 == b.sel1 && a.col == b.col;
}

void drawRow(int i, const Row& r) {
    const int y = kRowY0 + i * kRowH;
    L->fillRect(0, y, 320, kRowH, kBg);
    switch (r.kind) {
        case Kind::Text:
            L->setFont(&fonts::Font2);
            L->setTextColor(r.col, kBg);
            L->drawString(r.a, 4, y + 3);
            L->setTextColor(kDim, kBg);
            L->drawString(r.b, 4, y + 21);
            break;
        case Kind::Adjust:
            L->setFont(&fonts::Font2);
            L->setTextColor(kDim, kBg);
            L->drawString(r.a, 4, y + 2);
            L->setFont(&fonts::FreeSansBold9pt7b);
            L->setTextColor(kFg, kBg);
            L->drawString(r.b, 4, y + 20);
            button(kAdjMinusX, y + 2, 52, 36, "-", kBtn);
            button(kAdjPlusX, y + 2, 52, 36, "+", kBtn);
            break;
        case Kind::Buttons: {
            const uint16_t lb = (r.hot & 4) ? kAlarm : ((r.hot & 1) ? kBtnOn : kBtn);
            const uint16_t rb = (r.hot & 8) ? kAlarm : ((r.hot & 2) ? kBtnOn : kBtn);
            if (!r.b[0]) {
                button(4, y + 2, 312, 36, r.a, lb);
            } else {
                button(4, y + 2, 154, 36, r.a, lb);
                button(162, y + 2, 154, 36, r.b, rb);
            }
            break;
        }
        case Kind::Big: {
            L->setFont(&fonts::FreeSansBold12pt7b);
            int x = 20;
            const int len = static_cast<int>(strlen(r.a));
            for (int k = 0; k < len; ++k) {
                const char ch[2] = {r.a[k], 0};
                const int w = L->textWidth(ch);
                const bool sel = k >= r.sel0 && k < r.sel1;
                if (sel) L->fillRect(x, y + 2, w, 34, kAccent);
                L->setTextColor(kFg, sel ? kAccent : kBg);
                L->drawString(ch, x, y + 9);
                x += w;
            }
            break;
        }
        case Kind::Empty: break;
    }
}
}  // namespace

namespace menu {

void open(lgfx::LGFX_Device* lcd, const Snapshot& s) {
    L = lcd;
    g_open = true;
    g_page = kStatus;
    g_pend_until.clear();      // nothing left over from a previous visit
    g_confirm_until.clear();
    g_note_until.clear();
    g_sc.until.clear();
    g_prof_until.clear();
    enterPage(s);
}

void close() { g_open = false; }
bool isOpen() { return g_open; }

void draw(const Snapshot& s, bool full) {
    if (!g_open || !L) return;
    if (full) {
        L->fillScreen(kBg);
        drawHeader(s);
        for (bool& v : g_shown_valid) v = false;
    }
    Row rows[kRows];
    build(s, rows);
    for (int i = 0; i < kRows; ++i) {
        if (g_shown_valid[i] && same(rows[i], g_shown[i])) continue;
        drawRow(i, rows[i]);
        g_shown[i] = rows[i];
        g_shown_valid[i] = true;
    }
}

void press(int16_t x, int16_t y, bool repeat, const Snapshot& s) {
    if (!g_open) return;
    if (y < 34) {
        if (repeat) return;
        const bool nav = x < 46 || x >= 228;
        if (nav && g_page == kSched && g_se.touched && !active(g_leave_until)) {
            g_leave_until.arm(millis(), 3000);
            note("NON salvato: APPLICA, o tocca ancora per uscire");
            draw(s, false);
            return;
        }
        if (x < 46) g_page = static_cast<Page>((g_page + kPages - 1) % kPages);
        else if (x >= 228 && x < 275) g_page = static_cast<Page>((g_page + 1) % kPages);
        else if (x >= 275) { close(); return; }
        else return;
        enterPage(s);
        draw(s, true);
        return;
    }
    const int i = (y - kRowY0) / kRowH;
    if (i < 0 || i >= kRows || !g_shown_valid[i]) return;
    const Row& r = g_shown[i];
    if (r.kind == Kind::Adjust) {
        if (x >= kAdjMinusX && x < kAdjMinusX + 54) act(i, kMinus, repeat, s);
        else if (x >= kAdjPlusX) act(i, kPlus, repeat, s);
    } else if (r.kind == Kind::Buttons) {
        act(i, (!r.b[0] || x < 160) ? kLeft : kRight, repeat, s);
    }
    draw(s, false);   // immediate feedback
}

bool repeats(int16_t x, int16_t y) {
    if (!g_open || y < kRowY0) return false;
    const int i = (y - kRowY0) / kRowH;
    if (i < 0 || i >= kRows || !g_shown_valid[i]) return false;
    if (g_shown[i].kind == Kind::Adjust) return x >= kAdjMinusX;
    return (g_page == kTime || g_page == kReturn) && i == 3;
}

}  // namespace menu
