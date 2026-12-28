#include "timekeeper.h"
#include <Arduino.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <sys/time.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "base_config.h"
#include "tm_util.h"

namespace {
constexpr uint32_t kRtcMagic = 0x54494D45;   // "TIME"
RTC_NOINIT_ATTR uint32_t g_rtc_magic;
RTC_NOINIT_ATTR uint8_t g_rtc_src;
RTC_NOINIT_ATTR uint32_t g_rtc_set_unix;

// offer() runs from the radio task (node RTC) and the control task (phone / manual): the decision
// and settimeofday() must be one step, or a node time can land right after the phone's and win.
SemaphoreHandle_t g_offer_mtx = nullptr;
volatile bool g_valid = false;
volatile TimeSrc g_src = TimeSrc::None;
volatile uint32_t g_set_unix = 0;     // when the current source last set the clock
}  // namespace

namespace timekeeper {

void begin() {
    g_offer_mtx = xSemaphoreCreateMutex();
    setenv("TZ", cfg::kTz, 1);
    tzset();
    const esp_reset_reason_t rr = esp_reset_reason();
    const bool soft = rr == ESP_RST_SW || rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT ||
                      rr == ESP_RST_WDT;
    const uint32_t t = static_cast<uint32_t>(time(nullptr));
    if (soft && g_rtc_magic == kRtcMagic && tmu::plausibleUnix(t) && g_rtc_src >= 1 && g_rtc_src <= 4) {
        g_valid = true;
        g_src = static_cast<TimeSrc>(g_rtc_src);
        g_set_unix = g_rtc_set_unix;
        Serial.printf("[time] kept across reset: %lu (src %u)\n", static_cast<unsigned long>(t), g_rtc_src);
    } else {
        g_rtc_magic = 0;
    }
}

bool offerLocked(TimeSrc src, uint32_t unix_utc);

bool offer(TimeSrc src, uint32_t unix_utc) {
    if (!tmu::plausibleUnix(unix_utc) || src == TimeSrc::None || !g_offer_mtx) return false;
    if (xSemaphoreTake(g_offer_mtx, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    const bool r = offerLocked(src, unix_utc);
    xSemaphoreGive(g_offer_mtx);
    return r;
}

bool offerLocked(TimeSrc src, uint32_t unix_utc) {
    const uint32_t cur = static_cast<uint32_t>(time(nullptr));
    if (g_valid && src == TimeSrc::Ntp && g_src == TimeSrc::Ntp && unix_utc + 2 >= cur && unix_utc <= cur + 2) {
        g_set_unix = g_rtc_set_unix = unix_utc;   // confirmed: the 24 h of trust start again
        return false;
    }
    bool apply = false;
    if (!g_valid) apply = true;
    else if (timeRank(src) > timeRank(g_src)) apply = true;
    else if (src == g_src) apply = (unix_utc > cur + 2) || (unix_utc + 2 < cur);
    else apply = cur > g_set_unix + 86400u;   // worse source only if the better one is > 24 h old
    if (!apply) return false;
    if (src != TimeSrc::Manual && src != TimeSrc::Ntp && g_valid) {
        const int64_t diff = static_cast<int64_t>(unix_utc) - cur;
        if (diff >= -2 && diff <= 2) return false;   // already in agreement
    }
    timeval tv = {static_cast<time_t>(unix_utc), 0};
    settimeofday(&tv, nullptr);
    g_src = src;
    g_set_unix = unix_utc;
    g_valid = true;
    g_rtc_magic = kRtcMagic;
    g_rtc_src = static_cast<uint8_t>(src);
    g_rtc_set_unix = unix_utc;
    Serial.printf("[time] set to %lu from %s\n", static_cast<unsigned long>(unix_utc), timeSrcName(src, false));
    return true;
}

bool valid() { return g_valid; }
TimeSrc source() { return g_src; }
uint32_t now() { return g_valid ? static_cast<uint32_t>(time(nullptr)) : 0; }

tmc::WallTime wall(uint8_t* hour, uint8_t* minute) {
    tmc::WallTime w;
    if (!g_valid) return w;
    const time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    w.valid = true;
    w.wday = static_cast<uint8_t>((lt.tm_wday + 6) % 7);   // tm: 0 = Sunday -> 0 = Monday
    w.minute = static_cast<uint16_t>(lt.tm_hour * 60 + lt.tm_min);
    w.day_number = static_cast<uint32_t>(tmu::daysFromCivil(lt.tm_year + 1900, static_cast<unsigned>(lt.tm_mon + 1),
                                                            static_cast<unsigned>(lt.tm_mday)));
    if (hour) *hour = static_cast<uint8_t>(lt.tm_hour);
    if (minute) *minute = static_cast<uint8_t>(lt.tm_min);
    return w;
}

}  // namespace timekeeper
