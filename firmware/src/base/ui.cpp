#include "ui.h"
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <cmath>
#include <ctime>
#include "base_config.h"
#include "history.h"
#include "led.h"
#include "light.h"
#include "radio_base.h"
#include "shared.h"
#include "status_text.h"
#include "touch.h"
#include "tm_deadline.h"
#include "ui_menu.h"

#ifndef TM_LCD_ST7789
#define TM_LCD_ST7789 1
#endif
#ifndef TM_LCD_BGR
#define TM_LCD_BGR 0
#endif
#ifndef TM_LCD_INVERT
#define TM_LCD_INVERT 0
#endif
#ifndef TM_LCD_ROTATION
#define TM_LCD_ROTATION 1
#endif

namespace {

class Lcd : public lgfx::LGFX_Device {
#if TM_LCD_ST7789
    lgfx::Panel_ST7789 panel_;
#else
    lgfx::Panel_ILI9341 panel_;
#endif
    lgfx::Bus_SPI bus_;
    lgfx::Light_PWM light_;

public:
    Lcd() {
        {
            auto c = bus_.config();
            c.spi_host = SPI2_HOST;   // HSPI
            c.spi_mode = 0;
            c.freq_write = 40000000;
            c.freq_read = 16000000;
            c.spi_3wire = false;
            c.use_lock = true;
            c.dma_channel = SPI_DMA_CH_AUTO;
            c.pin_sclk = cfg::kPinLcdSclk;
            c.pin_mosi = cfg::kPinLcdMosi;
            c.pin_miso = cfg::kPinLcdMiso;
            c.pin_dc = cfg::kPinLcdDc;
            bus_.config(c);
            panel_.setBus(&bus_);
        }
        {
            auto c = panel_.config();
            c.pin_cs = cfg::kPinLcdCs;
            c.pin_rst = -1;
            c.pin_busy = -1;
            c.panel_width = 240;
            c.panel_height = 320;
            c.memory_width = 240;
            c.memory_height = 320;
            c.offset_x = 0;
            c.offset_y = 0;
            c.offset_rotation = 0;
            c.readable = false;
            c.invert = TM_LCD_INVERT != 0;
            c.rgb_order = TM_LCD_BGR != 0;
            c.dlen_16bit = false;
            c.bus_shared = false;
            panel_.config(c);
        }
        {
            auto c = light_.config();
            c.pin_bl = cfg::kPinLcdBl;
            c.invert = false;
            c.freq = 12000;
            c.pwm_channel = 7;
            light_.config(c);
            panel_.setLight(&light_);
        }
        setPanel(&panel_);
    }
};

Lcd g_lcd;

// ---- colours ----
constexpr uint16_t kBg = TFT_BLACK;
constexpr uint16_t kFg = TFT_WHITE;
constexpr uint16_t kDim = 0x8410;       // grey
constexpr uint16_t kAccent = 0xFD20;    // orange (heating)
constexpr uint16_t kBlue = 0x3D9F;
constexpr uint16_t kBtn = 0x2945;       // dark blue-grey
constexpr uint16_t kBtnOn = 0x04B3;     // teal
constexpr uint16_t kAlarm = 0xC000;     // dark red
constexpr uint16_t kSimBg = 0x780F;     // purple: bench simulation running

enum BtnId : uint8_t { kNone = 0, kMinus, kPlus, kAuto, kComfort, kNight, kAway, kClock, kOff, kGraph, kInfo };
constexpr uint32_t kMenuTimeoutS = 120;   // hidden pages: more time to read and edit

struct Btn {
    int16_t x, y, w, h;
    BtnId id;
    const char* label;
};

const Btn kHomeBtns[] = {
    {180, 78, 62, 52, kMinus, "-"}, {252, 78, 62, 52, kPlus, "+"},
    {2, 188, 77, 50, kAuto, "AUTO"}, {82, 188, 77, 50, kComfort, "GIORNO"},
    {162, 188, 77, 50, kNight, "NOTTE"}, {242, 188, 76, 50, kAway, "VIA"},
    {232, 0, 88, 26, kClock, ""},
    {176, 1, 54, 25, kOff, "OFF"},   // SPENTO: second tap within 3 s confirms
    {0, 30, 176, 100, kGraph, ""},   // tap the room temperature: graph screen
    {0, 160, 320, 26, kInfo, ""},    // info line: tappable only when it says "Tocca qui ..." (Tone::Action)
};
constexpr uint16_t kRed = 0xF800;       // valve-open dot and graph strip
constexpr uint16_t kSpCol = kAccent;    // setpoint line on the graph
constexpr uint16_t kGrid = 0x2104;

// ---- graph screen (tap the big temperature) ----
bool g_graph = false;
int g_graph_range = 2;                  // index in kRanges (6 h)
uint32_t g_graph_drawn_ms = 0;
constexpr uint32_t kRanges[] = {1, 3, 6, 12, 24, 48};   // hours
constexpr int kNRanges = 6;
constexpr int kGx0 = 34, kGx1 = 316, kGy0 = 54, kGy1 = 164;   // plot area
constexpr int kGStripY = 167, kGStripH = 8;                    // valve-open strip
constexpr int kGAxisY = 178;                                   // clock times under the strip
constexpr int kGBtnY = 200, kGBtnH = 38;                       // range buttons: finger-sized
history::Point g_pts[kGx1 - kGx0];
// pulsing dots in the top bar: heating wanted (blue) and valve open (red)
int c_dot_heat = -1, c_dot_valve = -1;

Settings g_set;
volatile bool g_on = true;
bool g_eco_cpu = true;         // Settings::eco_cpu: 80 MHz while the screen is off
uint32_t g_off_since_ms = 0;
volatile uint32_t g_last_on_ms = 0;
uint32_t g_last_touch_ms = 0;
bool g_wake_guard = false;
bool g_pressed = false;
int g_stable = 0;
uint32_t g_press_ms = 0, g_repeat_ms = 0;
BtnId g_btn = kNone;
int16_t g_px = 0, g_py = 0;          // where the current press started
bool g_long_done = false;
bool g_dump_raw = false;
uint32_t g_last_draw_ms = 0;
bool g_dirty_all = true;
// optimistic setpoint shown right after a +/- press
double g_pending_sp = 0;
tmu::Deadline g_pending_until;
// no valid temperature (LIMP): -/+ pick the manual heat level instead of the setpoint
constexpr double kLimpLevels[] = {0.0, 0.10, 0.20, 0.30};
double g_pending_limp = 0;
tmu::Deadline g_limp_until;
char c_splabel[24];
uint16_t k_splabel;
tmu::Deadline g_off_arm_until;     // OFF button armed (waiting for the confirming tap)
int c_off = -1;
// short feedback in the status line: a request could not be queued, or "window closed" tapped
tmu::Deadline g_fail_until;
tmu::Deadline g_resume_until;
// last snapshot with data: a lock timeout (seq == 0) must never make -/+ act on default values
Snapshot g_good;
// caches for change detection
char c_mode[40], c_clock[8], c_temp[12], c_est[12], c_rh[16], c_sp[12], c_status[64], c_info[64];
uint16_t k_mode, k_clock, k_temp, k_est, k_rh, k_sp, k_status, k_info;   // colour last drawn per field
int c_active = -1;
uint16_t c_info_bg = 0;

// The 4th mode button reads VIA, or ARRIVO (orange) while the house is in VIA / SPENTO.
bool arrivalButton(tmc::Mode m) { return m == tmc::Mode::Away || m == tmc::Mode::Off; }

// Home button lit for a mode (none while SPENTO).
BtnId modeButton(tmc::Mode m) {
    switch (m) {
        case tmc::Mode::Auto: return kAuto;
        case tmc::Mode::Comfort: return kComfort;
        case tmc::Mode::Night: return kNight;
        case tmc::Mode::Away: return kAway;
        default: return kNone;
    }
}

const Btn* findBtn(BtnId id) {
    for (const Btn& b : kHomeBtns)
        if (b.id == id) return &b;
    return nullptr;
}

void drawButton(const Btn& b, bool active, const char* label = nullptr, uint16_t bg = 0, uint16_t fg = kFg) {
    g_lcd.fillRoundRect(b.x, b.y, b.w, b.h, b.h < 30 ? 6 : 8, bg ? bg : (active ? kBtnOn : kBtn));
    g_lcd.setTextColor(fg);
    g_lcd.setTextDatum(lgfx::middle_center);
    if (b.id == kMinus || b.id == kPlus) {
        g_lcd.setFont(&fonts::FreeSansBold24pt7b);
        // draw +/- as bars: font glyphs sit off-centre
        const int cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        g_lcd.fillRect(cx - 14, cy - 3, 28, 6, kFg);
        if (b.id == kPlus) g_lcd.fillRect(cx - 3, cy - 14, 6, 28, kFg);
    } else {
        g_lcd.setFont(&fonts::FreeSansBold9pt7b);
        g_lcd.drawString(label ? label : b.label, b.x + b.w / 2, b.y + b.h / 2);
    }
    g_lcd.setTextDatum(lgfx::top_left);
}

void degree(int x, int y, int r, uint16_t col) {
    g_lcd.drawCircle(x, y, r, col);
    g_lcd.drawCircle(x, y, r - 1, col);
}

// Draw text in a cleared box only if the text or its colour changed. pad = text inset from x.
// Returns true when it drew (the box was cleared).
bool field(char* cache, size_t cap, uint16_t* ccol, const char* txt, int x, int y, int w, int h,
           const lgfx::IFont* font, uint16_t fg, uint16_t bg, bool deg = false, int pad = 0) {
    if (!g_dirty_all && strcmp(cache, txt) == 0 && *ccol == fg) return false;
    strncpy(cache, txt, cap - 1);
    cache[cap - 1] = 0;
    *ccol = fg;
    g_lcd.fillRect(x, y, w, h, bg);
    g_lcd.setFont(font);
    g_lcd.setTextColor(fg, bg);
    g_lcd.drawString(txt, x + pad, y);
    if (deg && txt[0] && txt[0] != '-') {
        const int tw = g_lcd.textWidth(txt);
        degree(x + pad + tw + 6, y + 6, 4, fg);
    }
    return true;
}

// Bold font if the text fits in w, else the regular one (narrower).
const lgfx::IFont* fitFont(const char* txt, int w) {
    g_lcd.setFont(&fonts::FreeSansBold9pt7b);
    return g_lcd.textWidth(txt) <= w ? static_cast<const lgfx::IFont*>(&fonts::FreeSansBold9pt7b)
                                     : static_cast<const lgfx::IFont*>(&fonts::FreeSans9pt7b);
}

// Colours of the shared status texts (status_text.h).
uint16_t toneFg(Tone t) {
    switch (t) {
        case Tone::Dim: return kDim;
        case Tone::Accent: return kAccent;
        default: return kFg;
    }
}
uint16_t toneBg(Tone t) {
    switch (t) {
        case Tone::Alarm: return kAlarm;
        case Tone::Sim: return kSimBg;
        case Tone::Action: return kBtnOn;
        default: return kBg;
    }
}

// Colour c at f/8 of its brightness (RGB565).
uint16_t dim565(uint16_t c, int f) {
    const int r = ((c >> 11) & 0x1F) * f / 8, g = ((c >> 5) & 0x3F) * f / 8, b = (c & 0x1F) * f / 8;
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}
// 1.6 s breathing cycle: brightness level 3..8 (0 = dot hidden)
int pulseLevel(uint32_t now) {
    const uint32_t ph = now % 1600u;
    const uint32_t tri = ph < 800u ? ph : 1600u - ph;   // 0..800..0
    return 3 + static_cast<int>(tri * 5u / 800u);
}
void dot(int x, int y, int lvl, uint16_t col) {
    g_lcd.fillCircle(x, y, 6, kBg);
    if (lvl > 0) g_lcd.fillCircle(x, y, 5, dim565(col, lvl));
}
// small chart sign next to the humidity: tapping the temperature opens the graph
void graphIcon(int x, int y) {
    g_lcd.fillRect(x, y, 24, 18, kBg);
    g_lcd.drawFastVLine(x + 1, y + 1, 16, kDim);
    g_lcd.drawFastHLine(x + 1, y + 16, 22, kDim);
    const int px[] = {x + 4, x + 9, x + 14, x + 21}, py[] = {y + 13, y + 7, y + 10, y + 3};
    for (int k = 0; k < 3; ++k) {
        g_lcd.drawLine(px[k], py[k], px[k + 1], py[k + 1], kAccent);
        g_lcd.drawLine(px[k], py[k] + 1, px[k + 1], py[k + 1] + 1, kAccent);
    }
}

// ---- graph screen ----
int gBtnX(int k) { return 2 + k * 53; }

void drawGraph(const Snapshot& s) {
    const uint32_t hours = kRanges[g_graph_range];
    const int w = kGx1 - kGx0;
    uint32_t step_s = 0;
    const int n = history::read(hours * 3600u, g_pts, w, &step_s);
    g_lcd.fillScreen(kBg);
    char buf[48];
    // title: today's valve time (what the bill counts) + X. The range shows on its lit button.
    const unsigned long open_min = s.st.billed_today_s / 60u, times = s.st.pulses_today;
    if (s.st.billed_today_s == 0) snprintf(buf, sizeof buf, "Oggi la valvola non ha aperto");
    else snprintf(buf, sizeof buf, "Oggi: valvola aperta %lu min (%lu %s)", open_min, times, times == 1 ? "volta" : "volte");
    g_lcd.setFont(&fonts::FreeSans9pt7b);
    if (g_lcd.textWidth(buf) > 266 && s.st.billed_today_s != 0)
        snprintf(buf, sizeof buf, "Oggi: aperta %lu min (%lu %s)", open_min, times, times == 1 ? "volta" : "volte");
    g_lcd.setTextColor(kFg, kBg);
    g_lcd.setTextDatum(lgfx::top_left);
    g_lcd.drawString(buf, 6, 6);
    g_lcd.setFont(&fonts::FreeSansBold9pt7b);
    g_lcd.setTextColor(kFg);
    g_lcd.fillRoundRect(276, 0, 44, 28, 6, kAlarm);
    g_lcd.setTextDatum(lgfx::middle_center);
    g_lcd.drawString("X", 298, 15);
    g_lcd.setTextDatum(lgfx::top_left);
    // legend
    g_lcd.setFont(&fonts::Font2);
    g_lcd.fillRect(4, 38, 12, 3, kFg);
    g_lcd.setTextColor(kFg, kBg);
    g_lcd.drawString("stanza", 20, 31);
    g_lcd.fillRect(80, 38, 14, 3, kSpCol);
    g_lcd.setTextColor(kSpCol, kBg);
    g_lcd.drawString("impostata", 98, 31);
    g_lcd.fillRect(176, 34, 14, 8, kRed);
    g_lcd.setTextColor(kRed, kBg);
    g_lcd.drawString("valvola aperta", 194, 31);

    // y range from the data, whole degrees
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < n; ++i) {
        if (g_pts[i].has_t) { lo = g_pts[i].t_c < lo ? g_pts[i].t_c : lo; hi = g_pts[i].t_c > hi ? g_pts[i].t_c : hi; }
        if (g_pts[i].has_sp) { lo = g_pts[i].sp_c < lo ? g_pts[i].sp_c : lo; hi = g_pts[i].sp_c > hi ? g_pts[i].sp_c : hi; }
    }
    bool any_t = false;
    for (int i = 0; i < n; ++i) any_t = any_t || g_pts[i].has_t;
    const bool any = hi >= lo;
    int ylo = any ? static_cast<int>(std::floor(lo - 0.3f)) : 15;
    int yhi = any ? static_cast<int>(std::ceil(hi + 0.3f)) : 22;
    if (yhi - ylo < 3) { ylo -= (3 - (yhi - ylo)) / 2; yhi = ylo + 3; }
    const int span = yhi - ylo;
    const int gstep = span <= 6 ? 1 : (span <= 12 ? 2 : 5);
    auto ypix = [&](float c) { return kGy1 - static_cast<int>((c - ylo) * (kGy1 - kGy0) / span + 0.5f); };
    g_lcd.setTextDatum(lgfx::middle_right);
    g_lcd.setTextColor(kDim, kBg);
    for (int c = ylo; c <= yhi; ++c) {
        if (((c % gstep) + gstep) % gstep) continue;
        const int y = ypix(static_cast<float>(c));
        g_lcd.drawFastHLine(kGx0, y, w, kGrid);
        snprintf(buf, sizeof buf, "%d", c);
        g_lcd.drawString(buf, kGx0 - 4, y);
    }

    // x: clock time at 0, 1/3, 2/3; "adesso" at the right edge
    for (int k = 0; k <= 3; ++k) {
        const int x = kGx0 + w * k / 3;
        g_lcd.drawFastVLine(x < kGx1 ? x : kGx1 - 1, kGy0, kGy1 - kGy0, kGrid);
        if (k == 3) {
            g_lcd.setTextDatum(lgfx::top_right);
            g_lcd.drawString("adesso", kGx1, kGAxisY);
            continue;
        }
        const uint32_t ago_s = hours * 3600u * static_cast<uint32_t>(3 - k) / 3u;
        if (s.time_valid) {
            const time_t t = static_cast<time_t>(s.unix_time - ago_s);
            struct tm lt;
            localtime_r(&t, &lt);
            snprintf(buf, sizeof buf, "%02d:%02d", lt.tm_hour, lt.tm_min);
        } else if (ago_s % 3600u == 0) {
            snprintf(buf, sizeof buf, "-%lu h", static_cast<unsigned long>(ago_s / 3600u));
        } else {
            snprintf(buf, sizeof buf, "-%lu min", static_cast<unsigned long>(ago_s / 60u));
        }
        g_lcd.setTextDatum(k == 0 ? lgfx::top_left : lgfx::top_center);
        g_lcd.drawString(buf, x, kGAxisY);
    }
    g_lcd.setTextDatum(lgfx::top_left);
    g_lcd.drawRect(kGx0, kGy0, w, kGy1 - kGy0 + 1, kBtn);

    if (n > 0) {
        auto xpix = [&](int i) { return kGx0 + static_cast<int>((i + 0.5f) * w / n); };
        for (int i = 0; i < n; ++i) {   // valve strip: bar height = share of the time open
            if (!g_pts[i].valve_pct) continue;
            const int x0 = kGx0 + i * w / n, x1 = kGx0 + (i + 1) * w / n;
            int h = g_pts[i].valve_pct * kGStripH / 100;
            if (h < 1) h = 1;
            g_lcd.fillRect(x0, kGStripY + kGStripH - h, x1 - x0 < 1 ? 1 : x1 - x0, h, kRed);
        }
        for (int i = 1; i < n; ++i) {   // setpoint: steps
            if (!g_pts[i].has_sp || !g_pts[i - 1].has_sp) continue;
            const int ya = ypix(g_pts[i - 1].sp_c), yb = ypix(g_pts[i].sp_c);
            g_lcd.drawFastHLine(xpix(i - 1), ya, xpix(i) - xpix(i - 1) + 1, kSpCol);
            if (ya != yb) g_lcd.drawFastVLine(xpix(i), ya < yb ? ya : yb, (ya < yb ? yb - ya : ya - yb) + 1, kSpCol);
        }
        for (int i = 1; i < n; ++i) {   // room temperature: 2 px line
            if (!g_pts[i].has_t || !g_pts[i - 1].has_t) continue;
            const int xa = xpix(i - 1), ya = ypix(g_pts[i - 1].t_c), xb = xpix(i), yb = ypix(g_pts[i].t_c);
            g_lcd.drawLine(xa, ya, xb, yb, kFg);
            g_lcd.drawLine(xa, ya - 1, xb, yb - 1, kFg);
        }
    }
    if (!any_t) {
        g_lcd.setFont(&fonts::FreeSans9pt7b);
        g_lcd.setTextColor(kFg, kBg);
        g_lcd.setTextDatum(lgfx::middle_center);
        g_lcd.drawString("Dati in raccolta:", (kGx0 + kGx1) / 2, 100);
        g_lcd.drawString("un punto ogni 2 minuti", (kGx0 + kGx1) / 2, 122);
        g_lcd.setTextDatum(lgfx::top_left);
    }
    // range buttons
    g_lcd.setFont(&fonts::FreeSansBold9pt7b);
    g_lcd.setTextColor(kFg);
    g_lcd.setTextDatum(lgfx::middle_center);
    for (int k = 0; k < kNRanges; ++k) {
        g_lcd.fillRoundRect(gBtnX(k), kGBtnY, 51, kGBtnH, 6, k == g_graph_range ? kBtnOn : kBtn);
        snprintf(buf, sizeof buf, "%luh", static_cast<unsigned long>(kRanges[k]));
        g_lcd.drawString(buf, gBtnX(k) + 25, kGBtnY + kGBtnH / 2 + 1);
    }
    g_lcd.setTextDatum(lgfx::top_left);
    g_graph_drawn_ms = millis();
}

void graphPress(int16_t x, int16_t y) {
    if (y < 34 && x >= 262) { g_graph = false; g_dirty_all = true; return; }   // X: back to Home
    if (y >= kGBtnY - 6) {
        for (int k = 0; k < kNRanges; ++k)
            if (x >= gBtnX(k) && x < gBtnX(k) + 53 && k != g_graph_range) {
                g_graph_range = k;
                g_dirty_all = true;
            }
    }
}

// manual LIMP level on screen: the pending press, else what the controller runs
double limpShown(const Snapshot& s) {
    if (g_limp_until.active(millis())) return g_pending_limp;
    return s.st.limp_level >= 0.0 ? (s.st.limp_level < s.cfg.params.limp_max ? s.st.limp_level : s.cfg.params.limp_max)
                                  : s.st.u;
}

void drawHome(const Snapshot& s) {
    if (g_dirty_all) {
        g_lcd.fillScreen(kBg);
        g_lcd.drawFastHLine(0, 27, 320, kBtn);
        c_active = -1;
    }
    char buf[48];
    // top bar: mode + clock
    if (s.st.boost) snprintf(buf, sizeof buf, "FORZATO %lu'", static_cast<unsigned long>((s.st.boost_left_s + 59) / 60));
    else if (s.st.arrival) snprintf(buf, sizeof buf, "ARRIVO %lu'", static_cast<unsigned long>((s.st.arrival_left_s + 59) / 60));
    else if (s.mode == tmc::Mode::Auto && s.st.preheating) snprintf(buf, sizeof buf, "AUTO - Preriscaldo");
    else if (s.mode == tmc::Mode::Auto)
        snprintf(buf, sizeof buf, "AUTO - %s", s.st.period == tmc::Period::Comfort ? "Giorno" : "Notte");
    else snprintf(buf, sizeof buf, "%s", modeNameIt(s.mode));
    field(c_mode, sizeof c_mode, &k_mode, buf, 6, 5, 168, 20, fitFont(buf, 166), kFg, kBg);
    if (s.time_valid) snprintf(buf, sizeof buf, "%02u:%02u", s.hour, s.minute);
    else snprintf(buf, sizeof buf, "--:--");
    field(c_clock, sizeof c_clock, &k_clock, buf, 262, 5, 56, 20, &fonts::FreeSansBold9pt7b, s.time_valid ? kFg : kAlarm,
          kBg);

    // big room temperature; "(stima)" while it is a held reading (sensor silent, last value still used)
    if (s.st.fusion.src != tmc::TempSource::None) snprintf(buf, sizeof buf, "%.1f", s.st.fusion.t_c);
    else snprintf(buf, sizeof buf, "--.-");
    const bool temp_drawn = field(c_temp, sizeof c_temp, &k_temp, buf, 10, 40, 165, 60, &fonts::FreeSansBold24pt7b,
                                  s.st.valve_open ? kAccent : kFg, kBg, true);
    {
        g_lcd.setFont(&fonts::FreeSansBold24pt7b);
        int ex = 10 + g_lcd.textWidth(buf) + 4;   // right of the number, under the degree sign
        if (ex > 176 - 46) ex = 176 - 46;
        if (temp_drawn) c_est[0] = 1;             // the number's box was cleared: draw again
        field(c_est, sizeof c_est, &k_est, s.st.held && s.st.fusion.src != tmc::TempSource::None ? "(stima)" : "", ex,
              78, 176 - ex, 18, &fonts::Font2, kAccent, kBg);
    }
    if (s.st.fusion.rh_room >= 0) snprintf(buf, sizeof buf, "Umid. %.0f%%", s.st.fusion.rh_room);
    else buf[0] = 0;
    const bool rh_redraw = g_dirty_all || strcmp(c_rh, buf) != 0;
    field(c_rh, sizeof c_rh, &k_rh, buf, 12, 104, 136, 22, &fonts::FreeSans12pt7b, kBlue, kBg);
    if (rh_redraw) graphIcon(150, 106);

    // setpoint (optimistic while a +/- is pending); with no valid temperature: the manual level
    // "(modif.)": AUTO with a manual change, until the next schedule change
    const bool modified = s.mode == tmc::Mode::Auto && s.st.override_active && !s.st.boost && !s.st.arrival;
    field(c_splabel, sizeof c_splabel, &k_splabel, s.st.limp ? "Manuale" : (modified ? "Impostata (modif.)" : "Impostata"),
          196, 31, 122, 16, &fonts::Font2, s.st.limp ? kAccent : kDim, kBg, false, 4);
    if (s.st.limp) {
        const double u = limpShown(s);
        if (u <= 0.0) snprintf(buf, sizeof buf, "OFF");
        else snprintf(buf, sizeof buf, "%.0f%%", u * 100.0);
        field(c_sp, sizeof c_sp, &k_sp, buf, 196, 50, 110, 28, &fonts::FreeSansBold18pt7b, kAccent, kBg);
    } else {
        const double sp = g_pending_until.active(millis()) ? g_pending_sp : s.st.sp;
        if (s.st.heating_enabled) snprintf(buf, sizeof buf, "%.1f", sp);
        else snprintf(buf, sizeof buf, "--");
        field(c_sp, sizeof c_sp, &k_sp, buf, 196, 50, 110, 28, &fonts::FreeSansBold18pt7b, kFg, kBg, true);
    }

    // status + info lines (a failed request or a "window closed" tap shows briefly instead)
    TextLine line;
    statusLine(s, &line);
    if (g_fail_until.active(millis())) {
        snprintf(line.txt, sizeof line.txt, "Comando non arrivato: riprova");
        line.tone = Tone::Accent;
    }
    field(c_status, sizeof c_status, &k_status, line.txt, 6, 136, 314, 22, &fonts::FreeSans9pt7b, toneFg(line.tone), kBg);
    infoLine(s, &line);
    if (line.tone == Tone::Action && g_resume_until.active(millis())) {
        snprintf(line.txt, sizeof line.txt, "Riprendo il riscaldamento...");
        line.tone = Tone::Normal;
    }
    const uint16_t bg = toneBg(line.tone);
    if (g_dirty_all || bg != c_info_bg) c_info[0] = 1;   // force redraw on colour change
    c_info_bg = bg;
    field(c_info, sizeof c_info, &k_info, line.txt, 0, 160, 320, 24, &fonts::FreeSans9pt7b, kFg, bg, false, 6);

    // mode buttons: the active one teal; while VIA / SPENTO the 4th is ARRIVO (dark text on orange)
    const BtnId active = modeButton(s.mode);
    const int active_key = static_cast<int>(active) | (arrivalButton(s.mode) ? 0x100 : 0);
    if (g_dirty_all || active_key != c_active) {
        for (const Btn& b : kHomeBtns) {
            if (b.id != kAuto && b.id != kComfort && b.id != kNight && b.id != kAway) continue;
            if (b.id == kAway && arrivalButton(s.mode)) drawButton(b, false, "ARRIVO", kAccent, kBg);
            else drawButton(b, b.id == active);
        }
        c_active = active_key;
    }
    // OFF button in the top bar: grey with a light rim, red "OK?" while armed, red "SPENTO" while off
    const bool armed = g_off_arm_until.active(millis());
    const int off_state = s.mode == tmc::Mode::Off ? 2 : (armed ? 1 : 0);
    if (g_dirty_all || off_state != c_off) {
        if (const Btn* b = findBtn(kOff)) {
            g_lcd.fillRect(b->x - 1, 0, b->w + 2, 27, kBg);
            g_lcd.fillRoundRect(b->x, b->y, b->w, b->h, 6, off_state ? kAlarm : kDim);
            const Btn inner = {static_cast<int16_t>(b->x + 2), static_cast<int16_t>(b->y + 2),
                               static_cast<int16_t>(b->w - 4), static_cast<int16_t>(b->h - 4), kOff, ""};
            drawButton(inner, false, off_state == 1 ? "OK?" : "OFF", off_state ? kAlarm : kBtn);
        }
        c_off = off_state;
    }

    // pulsing dots: blue = heating wanted (a pulse running or scheduled), red = valve open
    const tmc::Status& st = s.st;
    const bool demand = st.heating_enabled && !st.waiting_sensors && (st.valve_open || st.next_action_s != UINT32_MAX);
    const int lvl = pulseLevel(millis());
    const int heat = demand ? lvl : 0, valve = st.valve_open ? lvl : 0;
    if (g_dirty_all || heat != c_dot_heat) { dot(239, 13, heat, kBlue); c_dot_heat = heat; }
    if (g_dirty_all || valve != c_dot_valve) { dot(253, 13, valve, kRed); c_dot_valve = valve; }
}

// Backlight level: fixed, or between min and max with the room light (sampled with the screen off).
uint8_t backlightLevel() {
    const int p = light::pct();
    if (!g_set.auto_brightness || p < 0) return g_set.brightness;
    const int lo = g_set.brightness_min, hi = g_set.brightness;
    return static_cast<uint8_t>(lo + (hi - lo) * p / 100);
}

const Btn* hit(int16_t x, int16_t y) {
    for (const Btn& b : kHomeBtns) {
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return &b;
    }
    return nullptr;
}

// false = the request queue was full: the status line says so for 3 s
bool post(ReqType t, int32_t i = 0, double d = 0.0) {
    Request r;
    r.type = t;
    r.i = i;
    r.d = d;
    if (shared::postRequest(r)) return true;
    g_fail_until.arm(millis(), 3000);
    return false;
}

void onPress(BtnId id, const Snapshot& s, bool repeat) {
    if (s.seq == 0) return;   // no data from the control task yet: never act on default values
    switch (id) {
        case kMinus:
        case kPlus: {
            if (s.st.limp) {   // no sensor: step through OFF / 10 / 20 / 30 % (capped at limp_max)
                const double cur = limpShown(s);
                double next = cur;
                if (id == kPlus) {
                    for (double l : kLimpLevels)
                        if (l > cur + 0.005 && l <= s.cfg.params.limp_max + 1e-9) { next = l; break; }
                } else {
                    for (double l : kLimpLevels)
                        if (l < cur - 0.005) next = l;
                }
                if (next == cur) return;
                g_pending_limp = next;
                g_limp_until.arm(millis(), 2500);
                if (!post(ReqType::SetLimpLevel, 0, next)) g_limp_until.clear();
                return;
            }
            if (!s.st.heating_enabled || s.mode == tmc::Mode::Off) return;   // OFF: nothing to adjust
            const double delta = id == kPlus ? 0.5 : -0.5;
            const double base = g_pending_until.active(millis()) ? g_pending_sp : s.st.sp;
            double nsp = base + delta;
            const double hi = s.mode == tmc::Mode::Away ? tmc::kAwayMaxC : tmc::kSetpointMax;   // same caps as the controller
            if (nsp < tmc::kSetpointMin) nsp = tmc::kSetpointMin;
            if (nsp > hi) nsp = hi;
            g_pending_sp = nsp;
            g_pending_until.arm(millis(), 2500);
            if (!post(ReqType::SetSetpoint, 0, nsp)) g_pending_until.clear();
            break;
        }
        case kAuto: if (!repeat) post(ReqType::SetMode, static_cast<int32_t>(tmc::Mode::Auto)); break;
        case kComfort: if (!repeat) post(ReqType::SetMode, static_cast<int32_t>(tmc::Mode::Comfort)); break;
        case kNight: if (!repeat) post(ReqType::SetMode, static_cast<int32_t>(tmc::Mode::Night)); break;
        case kOff:
            if (repeat || s.mode == tmc::Mode::Off) break;
            if (g_off_arm_until.active(millis())) {   // second tap: switch off
                g_off_arm_until.clear();
                post(ReqType::SetMode, static_cast<int32_t>(tmc::Mode::Off));
            } else {
                g_off_arm_until.arm(millis(), 3000);
            }
            break;
        case kGraph:
            if (repeat) break;
            g_graph = true;
            g_dirty_all = true;
            break;
        case kAway:
            if (repeat) break;
            if (arrivalButton(s.mode)) post(ReqType::Arrive);   // ARRIVO: back to AUTO + forced start
            else post(ReqType::SetMode, static_cast<int32_t>(tmc::Mode::Away));
            break;
        case kInfo: {   // "Tocca qui per riprendere il riscaldamento": the window is closed again
            if (repeat) break;
            TextLine line;
            infoLine(s, &line);
            if (line.tone == Tone::Action && post(ReqType::ResumeWindow)) g_resume_until.arm(millis(), 2500);
            break;
        }
        default: break;
    }
}

void screenOff() {
    g_on = false;
    g_off_since_ms = millis();
    g_lcd.setBrightness(0);
    g_lcd.sleep();
    menu::close();   // next wake-up always shows Home
    g_graph = false;
    // power saving: nothing to draw, so the CPU runs at 80 MHz (less heat in the 503 box). Wi-Fi,
    // ESP-NOW, the web server and the control task are fine at 80 MHz (APB clock unchanged).
    if (g_eco_cpu) setCpuFrequencyMhz(80);
}

void screenOnNow() {
    if (getCpuFrequencyMhz() != 240) setCpuFrequencyMhz(240);   // smooth drawing
    g_lcd.wakeup();
    g_lcd.setBrightness(backlightLevel());   // light level was measured while the screen was dark
    g_on = true;
    g_dirty_all = true;
    g_last_touch_ms = millis();
}

void handleTouch(const Snapshot& s) {
    const uint32_t now = millis();
    const TouchPoint tp = touch::read();
    if (tp.pressed && g_dump_raw)
        Serial.printf("[touch] raw x %u y %u z %u -> screen %d,%d\n", tp.raw_x, tp.raw_y, tp.z, tp.x, tp.y);
    g_stable = tp.pressed ? (g_stable < 3 ? g_stable + 1 : 3) : 0;
    const bool pressed = g_stable >= 2;   // two consecutive samples: ignore blips
    if (pressed) g_last_touch_ms = now;

    if (pressed && !g_on) {               // first touch only wakes the screen
        screenOnNow();
        g_wake_guard = true;
        return;
    }
    if (g_wake_guard) {                   // swallow the press that woke the screen / opened the menu
        if (!pressed) {
            g_wake_guard = false;
            g_pressed = false;
        }
        return;
    }
    if (menu::isOpen()) {                 // hidden settings pages
        if (pressed && !g_pressed) {
            g_pressed = true;
            g_press_ms = g_repeat_ms = now;
            g_px = tp.x;
            g_py = tp.y;
            menu::press(tp.x, tp.y, false, s);
            if (!menu::isOpen()) g_dirty_all = true;   // X: back to Home
        } else if (pressed && g_pressed) {
            if (menu::repeats(g_px, g_py) && now - g_press_ms > 600 && now - g_repeat_ms > 200) {
                g_repeat_ms = now;
                menu::press(g_px, g_py, true, s);
            }
        } else if (!pressed && g_pressed) {
            g_pressed = false;
        }
        return;
    }
    if (g_graph) {                        // graph screen: X and the range buttons
        if (pressed && !g_pressed) {
            g_pressed = true;
            graphPress(tp.x, tp.y);
        } else if (!pressed) {
            g_pressed = false;
        }
        return;
    }
    if (pressed && !g_pressed) {
        g_pressed = true;
        g_press_ms = g_repeat_ms = now;
        g_long_done = false;
        const Btn* b = hit(tp.x, tp.y);
        g_btn = b ? b->id : kNone;
        if (g_btn != kNone && g_btn != kClock) onPress(g_btn, s, false);
    } else if (pressed && g_pressed) {
        if ((g_btn == kMinus || g_btn == kPlus) && now - g_press_ms > 600 && now - g_repeat_ms > 250) {
            g_repeat_ms = now;
            onPress(g_btn, s, true);
        }
        if (g_btn == kClock && !g_long_done && now - g_press_ms > 2000) {   // hidden settings
            g_long_done = true;
            menu::open(&g_lcd, s);
            g_dirty_all = true;
            g_wake_guard = true;          // the long press must not also hit a menu button
        }
    } else if (!pressed && g_pressed) {
        g_pressed = false;
        g_btn = kNone;
    }
}
// Display settings and touch calibration come from the control task (single owner of Settings).
void applySettings(const Settings& c) {
    const TouchCal& a = c.touch;
    const TouchCal& b = g_set.touch;
    if (a.x_min != b.x_min || a.x_max != b.x_max || a.y_min != b.y_min || a.y_max != b.y_max ||
        a.swap_xy != b.swap_xy || a.invert_x != b.invert_x || a.invert_y != b.invert_y)
        touch::setCal(a);
    const bool bl = c.brightness != g_set.brightness || c.brightness_min != g_set.brightness_min ||
                    c.auto_brightness != g_set.auto_brightness;
    g_set.touch = a;
    g_set.brightness = c.brightness;
    g_set.brightness_min = c.brightness_min;
    g_set.auto_brightness = c.auto_brightness;
    g_set.screen_timeout_s = c.screen_timeout_s < 10 ? 10 : c.screen_timeout_s;
    if (bl && g_on) g_lcd.setBrightness(backlightLevel());   // show the new level at once
}
}  // namespace

namespace ui {

void begin(const Settings& s) {
    g_set = s;
    led::begin();   // RGB LED on the back of the CYD (led.h)
    pinMode(cfg::kPinSpeaker, OUTPUT);
    digitalWrite(cfg::kPinSpeaker, LOW);
    g_lcd.init();
    g_lcd.setRotation(TM_LCD_ROTATION);
    g_lcd.setBrightness(g_set.brightness);
    g_lcd.fillScreen(kBg);
    touch::begin(s.touch);
    light::begin();
    g_last_touch_ms = millis();
    g_last_on_ms = millis();
}

void colorTest() {
    g_lcd.fillRect(0, 0, 107, 240, TFT_RED);
    g_lcd.fillRect(107, 0, 106, 240, TFT_GREEN);
    g_lcd.fillRect(213, 0, 107, 240, TFT_BLUE);
    g_lcd.setFont(&fonts::FreeSansBold12pt7b);
    g_lcd.setTextColor(TFT_WHITE);
    g_lcd.setTextDatum(lgfx::middle_center);
    g_lcd.drawString("ROSSO", 53, 120);
    g_lcd.drawString("VERDE", 160, 120);
    g_lcd.drawString("BLU", 266, 120);
    g_lcd.setTextDatum(lgfx::top_left);
}

void loop() {
    Snapshot s = shared::read();
    if (s.seq != 0 && s.seq != g_good.seq) g_good = s;
    else if (s.seq == 0 && g_good.seq != 0) s = g_good;   // lock timeout: keep the last good data (never act on defaults)
    if (s.seq != 0) {
        applySettings(s.cfg);
        g_eco_cpu = s.cfg.eco_cpu != 0;
        if (!g_on && !g_eco_cpu && getCpuFrequencyMhz() != 240) setCpuFrequencyMhz(240);
    }
    handleTouch(s);
    const uint32_t now = millis();
    led::loop(s, now);
    light::poll(now, !g_on && now - g_off_since_ms >= 1000u);
    (void)g_pending_until.active(now);   // polled every loop so expired deadlines stay expired
    (void)g_limp_until.active(now);
    (void)g_off_arm_until.active(now);
    (void)g_fail_until.active(now);
    (void)g_resume_until.active(now);
    if (g_on) {
        g_last_on_ms = now;
        uint32_t timeout_s = g_set.screen_timeout_s;
        if (menu::isOpen() && timeout_s < kMenuTimeoutS) timeout_s = kMenuTimeoutS;
        if (now - g_last_touch_ms > timeout_s * 1000u) {
            screenOff();
            return;
        }
        if (g_dirty_all || now - g_last_draw_ms >= 250) {
            g_last_draw_ms = now;
            if (menu::isOpen()) menu::draw(s, g_dirty_all);
            else if (g_graph) { if (g_dirty_all || now - g_graph_drawn_ms >= 30000u) drawGraph(s); }   // new point every 2 min
            else drawHome(s);
            g_dirty_all = false;
        }
    }
}

uint32_t lastScreenOnMs() { return g_on ? millis() : g_last_on_ms; }
bool screenOn() { return g_on; }
void setRawTouchDump(bool on) { g_dump_raw = on; }

}  // namespace ui
