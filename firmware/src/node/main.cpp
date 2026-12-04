// TermoMade room node: reads the room climate every 30 s and reports it to the base over ESP-NOW.
// Optional DS3231 keeps the system clock across power cuts (the house has no internet).
// Reliability: loop watchdog, sensor retries + I2C bus recovery with escalating resets (and a
// restart after 10 min without a reading), MAC-level retries, channel re-scan, plausibility
// checks, pairing stored in NVS, nothing blocks longer than ~2 s (except a requested OTA).
// Health in every report: sensor error counters, battery (battery.h), firmware version.
#include "tm_deadline.h"
#include <Arduino.h>
#include <Wire.h>
#if defined(ESP32)
#include <esp_system.h>
#endif
#include "battery.h"
#include "display.h"
#include "node_config.h"
#include "ota.h"
#include "radio.h"
#include "sensors.h"
#include "tm_netkey.h"
#include "tm_protocol.h"
#include "tm_util.h"

namespace {
ClimateSensor g_sensor;
Ds3231 g_rtc;
Radio g_radio;

uint32_t g_next_report_ms = 0;
uint32_t g_last_hello_ms = 0;
int g_fail_streak = 0;
int g_noack_streak = 0;
constexpr int kNoAckBeforeHello = 10;   // reports (5 min at 30 s)
uint32_t g_led_off_ms = 0;
tmu::Deadline g_identify;
uint32_t g_boot_pressed_ms = 0;
uint32_t g_reports = 0, g_acked = 0;
ClimateReading g_last;
uint32_t g_last_read_ms = 0;
bool g_have_read = false;
bool g_ota_pending = false;   // kCmdOta received: run it from loop(), not from the frame handler

// Read the climate sensor (every report, and every 30 s while unpaired so the OLED shows it).
void measure() {
    g_last = g_sensor.read();
    g_last_read_ms = millis();
    g_have_read = true;
}

#if defined(ESP8266)
const char* resetReason() {
    static String r;
    r = ESP.getResetReason();
    return r.c_str();
}
#else
const char* resetReason() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: return "power-on";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "PANIC";
        case ESP_RST_INT_WDT: return "INT WDT";
        case ESP_RST_TASK_WDT: return "TASK WDT";
        case ESP_RST_WDT: return "WDT";
        case ESP_RST_BROWNOUT: return "BROWN-OUT";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        default: return "other";
    }
}
#endif

bool g_link_ok = false;   // last report reached the base and got its ACK
uint16_t g_tel_seq = 0;   // seq of the last telemetry sent (the base echoes it in the ACK)
tmp::Ack g_ack = {};      // last ACK from the base (setpoint, house temperature, valve) for the OLED
bool g_have_ack = false;

void ledWrite(bool on) {
    if (cfg::kPinLed < 0) return;
    digitalWrite(cfg::kPinLed, on == cfg::kLedActiveHigh ? HIGH : LOW);
}

void ledPulse(uint32_t ms) {
    ledWrite(true);
    g_led_off_ms = millis() + ms;
}

void serviceLed() {
    const uint32_t now = millis();
    if (g_identify.active(now)) {
        ledWrite((now / 100) % 2);
        return;
    }
    if (static_cast<int32_t>(now - g_led_off_ms) >= 0) ledWrite(false);
}

void handleFrame(const RxFrame& f) {
    const Pairing& p = g_radio.pairing();
    if (!p.paired || memcmp(f.mac, p.base_mac, 6) != 0) return;   // only our base
    union { tmp::Ack ack; tmp::Cmd cmd; } u;
    const uint8_t type = tmp::unseal(f.data, f.len, f.mac, netKey(), p.net_id, &u, sizeof u);
    if (type == tmp::kAck) {
        // only the answer to our last report (older ACKs, or recorded ones, are ignored)
        if (u.ack.echo_boot != g_radio.boot() || u.ack.h.seq != g_tel_seq) return;
        ++g_acked;
        ledPulse(30);
        g_radio.clearBaseNonce();   // the base knows us again
        g_ack = u.ack;
        g_have_ack = true;
        g_radio.setRole(u.ack.role);
        if (u.ack.report_s >= 10) g_radio.setReportS(u.ack.report_s);
        // phone time (best source) -> correct the RTC if it drifted or was never valid
        if (u.ack.time_src == tmp::kTimePhone && g_rtc.present() && tmu::plausibleUnix(u.ack.unix_time)) {
            uint32_t rtc = 0;
            bool valid = false;
            g_rtc.read(&rtc, &valid);
            const int64_t diff = static_cast<int64_t>(rtc) - static_cast<int64_t>(u.ack.unix_time);
            if (!valid || diff > 2 || diff < -2) {
                if (g_rtc.write(u.ack.unix_time))
                    Serial.printf("[rtc] set from phone time %lu (drift %lld s)\n",
                                  static_cast<unsigned long>(u.ack.unix_time), static_cast<long long>(diff));
            }
        }
    } else if (type == tmp::kCmd) {
        if (u.cmd.echo_boot != g_radio.boot() || u.cmd.echo_seq != g_tel_seq) return;   // not fresh
        Serial.printf("[cmd] %u from the base\n", u.cmd.cmd);
        switch (u.cmd.cmd) {
            case tmp::kCmdIdentify: g_identify.arm(millis(), 10000); break;
            case tmp::kCmdReboot: Serial.println("[cmd] reboot"); delay(50); ESP.restart(); break;
            case tmp::kCmdForget: g_radio.forget(); delay(50); ESP.restart(); break;
            case tmp::kCmdOta: g_ota_pending = true; break;
            default: break;
        }
    }
}

void drainRx(uint32_t wait_ms) {
    RxFrame f;
    const uint32_t t0 = millis();
    do {
        while (g_radio.receive(f, 0)) handleFrame(f);
        if (wait_ms) delay(5);
    } while (millis() - t0 < wait_ms);
}

void report() {
    const Pairing& p = g_radio.pairing();
    measure();

    tmp::Telemetry t = {};
    tmp::initHeader(t.h, tmp::kTelemetry, p.net_id, g_radio.nextSeq());
    t.node_type = tmp::kNodeRoom;
    t.fw_major = TM_FW_MAJOR;
    t.fw_minor = TM_FW_MINOR;
    t.uptime_min = static_cast<uint16_t>(millis() / 60000u);
    t.boot = g_radio.boot();
    if (g_last.ok) {
        tmp::addReading(t, tmp::kAirT, 0, tmp::toCenti(g_last.t_c));
        if (g_last.rh >= 0.0) tmp::addReading(t, tmp::kRelHum, 0, tmp::toCenti(g_last.rh));
    } else {
        t.status |= tmp::kStSensorError;
    }
    // health: sensor error counters, battery, the base's nonce until it ACKs us (fw 0.4)
    auto clamp16 = [](uint32_t v) { return static_cast<int16_t>(v > 32767u ? 32767u : v); };
    if (g_sensor.failedReports()) {
        tmp::addReading(t, tmp::kSensorErrors, 0, clamp16(g_sensor.streak()));
        tmp::addReading(t, tmp::kSensorErrors, 1, clamp16(g_sensor.failedReports()));
    }
    battery::measure();
    if (battery::present()) {
        t.battery_mv = battery::mv();
        tmp::addReading(t, tmp::kBatteryPct, 0, battery::pct());
        if (battery::low()) t.status |= tmp::kStLowBattery;
    }
    if (const uint32_t nonce = g_radio.baseNonce()) {
        tmp::addReading(t, tmp::kBaseNonce, 0, static_cast<int16_t>(nonce & 0xFFFFu));
        tmp::addReading(t, tmp::kBaseNonce, 1, static_cast<int16_t>(nonce >> 16));
    }
    if (g_rtc.present()) {
        t.status |= tmp::kStRtcPresent;
        uint32_t rtc = 0;
        bool valid = false;
        if (g_rtc.read(&rtc, &valid) && valid) {
            t.status |= tmp::kStRtcValid;
            t.rtc_time = rtc;
        }
    }
    const size_t len = tmp::telemetryLength(t.count);
    ++g_reports;
    g_tel_seq = t.h.seq;
    bool ok = g_radio.sendToBase(reinterpret_cast<const uint8_t*>(&t), len);
    if (!ok && ++g_fail_streak >= cfg::kFailsBeforeRescan) {
        // The base answers a HELLO from a known node at any time, with its real channel.
        Serial.println("[radio] base unreachable, asking for its channel (HELLO)");
        if (g_radio.helloSweep(tmp::kNodeRoom)) ok = g_radio.sendToBase(reinterpret_cast<const uint8_t*>(&t), len);
    }
    if (!ok) g_link_ok = false;
    if (ok) {
        g_fail_streak = 0;
        const uint32_t acked_before = g_acked;
        drainRx(cfg::kAckWaitMs);
        // The radio-level ACK only proves that some device with the base's MAC is on air. If the
        // base no longer answers with its own ACK frame (it forgot this node, or its network id
        // changed after a settings reset), send a HELLO so the pairing can be renewed. The stored
        // pairing stays until a HelloAck replaces it (the base may just be busy or restarting).
        g_link_ok = g_acked != acked_before;
        if (g_acked != acked_before) g_noack_streak = 0;
        else if (++g_noack_streak >= kNoAckBeforeHello) {
            Serial.println("[radio] base does not answer our reports: HELLO");
            g_noack_streak = 0;
            g_radio.helloSweep(tmp::kNodeRoom);
        }
    }
    if (g_last.ok)
        Serial.printf("[report] T %.2f C RH %.1f %% -> %s (sent %lu, acked %lu, sensor errors %lu)\n", g_last.t_c,
                      g_last.rh, ok ? "ok" : "FAILED", static_cast<unsigned long>(g_reports),
                      static_cast<unsigned long>(g_acked), static_cast<unsigned long>(g_sensor.errors()));
    else
        Serial.printf("[report] SENSOR ERROR (%lu in a row) -> %s\n", static_cast<unsigned long>(g_sensor.streak()),
                      ok ? "ok" : "FAILED");
    if (g_sensor.needsRestart()) {   // 10 min without a reading and the resets did not help
        Serial.println("[sensor] no reading for 10 min: restarting the node");
        delay(100);
        ESP.restart();
    }
}

void handleButton() {
    if (digitalRead(cfg::kPinBoot) == LOW) {
        if (g_boot_pressed_ms == 0) g_boot_pressed_ms = millis();
        else if (millis() - g_boot_pressed_ms > cfg::kForgetHoldMs) {
            Serial.println("[button] held: forgetting pairing");
            g_radio.forget();
            delay(100);
            ESP.restart();
        }
    } else {
        g_boot_pressed_ms = 0;
    }
}

void handleSerial() {
    static char buf[32];
    static uint8_t n = 0;
    while (Serial.available()) {
        const char c = static_cast<char>(Serial.read());
        if (c == '\r' || c == '\n') {
            buf[n] = 0;
            if (!strcmp(buf, "forget")) { g_radio.forget(); ESP.restart(); }
            else if (!strcmp(buf, "status")) {
                const Pairing& p = g_radio.pairing();
                Serial.printf("fw %d.%d image %s boot %lu, paired %d net %u ch %u role %u report %u s\n", TM_FW_MAJOR,
                              TM_FW_MINOR, ota::imageName(), static_cast<unsigned long>(g_radio.boot()), p.paired,
                              p.net_id, p.channel, p.role, p.report_s);
                Serial.printf("sensor %s: last T %.2f RH %.1f ok %d, errors %lu attempts / %lu reports (%lu in a row)\n",
                              g_sensor.name(), g_last.t_c, g_last.rh, g_last.ok, static_cast<unsigned long>(g_sensor.errors()),
                              static_cast<unsigned long>(g_sensor.failedReports()), static_cast<unsigned long>(g_sensor.streak()));
                Serial.printf("reports %lu acked %lu, battery %u mV %d %%\n", static_cast<unsigned long>(g_reports),
                              static_cast<unsigned long>(g_acked), battery::mv(), battery::pct());
            } else if (!strncmp(buf, "bat", 3)) {
                battery::console(buf[3] == ' ' ? buf + 4 : nullptr);
            } else if (!strcmp(buf, "ota")) {
                g_ota_pending = true;
            } else if (n) Serial.println("commands: status, bat [cal <mV>|off], ota, forget");
            n = 0;
        } else if (n < sizeof(buf) - 1) {
            buf[n++] = c;
        }
    }
}
}  // namespace

void setup() {
    Serial.begin(115200);
    delay(300);
#if defined(ESP32)
    setCpuFrequencyMhz(cfg::kCpuMhz);   // ESP8266: 80 MHz by default
#endif
    if (cfg::kPinLed >= 0) pinMode(cfg::kPinLed, OUTPUT);
    ledWrite(false);
    pinMode(cfg::kPinBoot, INPUT_PULLUP);
    Serial.printf("\nTermoMade room node fw %d.%d, reset: %s\n", TM_FW_MAJOR, TM_FW_MINOR, resetReason());

#if defined(ESP8266)
    Wire.begin(cfg::kPinSda, cfg::kPinScl);
    Wire.setClock(cfg::kI2cHz);
#else
    Wire.begin(cfg::kPinSda, cfg::kPinScl, cfg::kI2cHz);
    Wire.setTimeOut(50);
#endif
    display::begin();
    g_sensor.begin();
    measure();   // first reading for the OLED right away
    g_rtc.begin(Wire);
    battery::begin();
    if (!g_radio.begin()) {
        Serial.println("[radio] init failed: restarting in 5 s");
        delay(5000);
        ESP.restart();
    }
#if defined(ESP32)
    enableLoopWDT();   // loop() must return within the task-watchdog timeout (5 s)
#endif                 // ESP8266: the core's software watchdog (loop must yield within ~3 s)
    g_next_report_ms = millis() + 2000;
}

void loop() {
    handleButton();
    handleSerial();
    serviceLed();
    drainRx(0);

    const uint32_t now = millis();
    {
        NodeView v;
        v.sensor_ok = g_last.ok;
        v.t_c = g_last.t_c;
        v.rh = g_last.rh;
        v.link = !g_radio.pairing().paired ? Link::Unpaired : (g_link_ok ? Link::Ok : Link::NoAnswer);
        v.channel = g_radio.pairing().channel;
        v.identify = g_identify.active(now);
        v.bat_pct = battery::pct();
        v.updating = g_ota_pending;
        if (g_have_ack && v.link == Link::Ok) {
            v.base = true;
            v.base_t_ok = g_ack.control_t != INT16_MIN;
            v.base_t_c = tmp::fromCenti(g_ack.control_t);
            v.base_sp_c = tmp::fromCenti(g_ack.setpoint);
            v.valve = g_ack.valve;
            v.mode = g_ack.mode;
            v.alarms = g_ack.alarms;
        }
        display::show(v, now);
    }
    if (g_ota_pending) {   // after the OLED showed "aggiornamento"
        g_ota_pending = false;
        ota::run();          // returns only if it failed (a new firmware restarts the node)
        g_radio.restoreChannel();
        g_next_report_ms = millis() + 1000;
        return;
    }
    if (!g_radio.pairing().paired) {
        if (now - g_last_hello_ms >= cfg::kHelloPeriodMs) {
            g_last_hello_ms = now;
            ledPulse(50);
            g_radio.helloSweep(tmp::kNodeRoom);
        }
        if (!g_have_read || now - g_last_read_ms >= 30000u) measure();   // the OLED shows it before pairing too
        g_next_report_ms = now + 2000;   // first report soon after pairing, never a stale deadline
        delay(10);
        return;
    }
    if (static_cast<int32_t>(now - g_next_report_ms) >= 0) {
        const uint32_t period = static_cast<uint32_t>(g_radio.pairing().report_s) * 1000u;
        g_next_report_ms += period;
        if (static_cast<int32_t>(now - g_next_report_ms) >= 0) g_next_report_ms = now + period;   // fell behind
        report();
    }
    delay(10);
}
