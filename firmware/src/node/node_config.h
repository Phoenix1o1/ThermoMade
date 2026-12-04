// TermoMade room node — build configuration.
// Boards: ESP32 DevKit / WROOM-32 (node_*), ESP8266 Wemos D1 mini / NodeMCU Amica (node8266_*),
// Heltec WiFi Kit 8 = HTIT-W8266 with 0.91" OLED (heltec8_*, TM_NODE_OLED=1).
#pragma once
#include <cstdint>

#define TM_FW_MAJOR 0
#define TM_FW_MINOR 4

#if !defined(TM_NODE_SENSOR_SHT4X) && !defined(TM_NODE_SENSOR_DHT22)
#error "Select a room sensor: -D TM_NODE_SENSOR_SHT4X=1 or -D TM_NODE_SENSOR_DHT22=1 (see platformio.ini)"
#endif
#if defined(TM_NODE_SENSOR_SHT4X) && defined(TM_NODE_SENSOR_DHT22)
#error "Select only one room sensor"
#endif

namespace cfg {
#if defined(ESP8266)
// D1 mini / NodeMCU / Heltec Kit 8: I2C on D2 = GPIO4 (SDA), D1 = GPIO5 (SCL); the Heltec OLED
// (0x3C) is on the same bus as the SHT (0x44) and the DS3231 (0x68).
constexpr int kPinSda = 4;
constexpr int kPinScl = 5;
#if defined(TM_NODE_OLED)
constexpr int kPinLed = -1;          // Heltec: the OLED shows the link instead
#else
constexpr int kPinLed = 2;           // ESP-12 module LED (D4), active LOW
#endif
constexpr bool kLedActiveHigh = false;
constexpr int kPinBoot = 0;          // FLASH / PRG button (D3): hold 3 s = forget pairing (D1 mini: short D3 to GND)
constexpr int kPinOledReset = 16;    // Heltec Kit 8
#ifdef TM_DHT_PIN
constexpr int kPinDht = TM_DHT_PIN;
#else
constexpr int kPinDht = 14;          // D5
#endif
#else
constexpr int kPinSda = 21;          // I2C: SHT4x/SHT31 (0x44) + DS3231 (0x68)
constexpr int kPinScl = 22;
constexpr int kPinLed = 2;           // on-board LED (active HIGH on most DevKits)
constexpr bool kLedActiveHigh = true;
constexpr int kPinBoot = 0;          // BOOT button: hold 3 s = forget pairing
#ifdef TM_DHT_PIN
constexpr int kPinDht = TM_DHT_PIN;
#else
constexpr int kPinDht = 4;
#endif
#endif
constexpr uint32_t kI2cHz = 100000;
constexpr uint32_t kReportDefaultS = 30;   // telemetry period (the base may change it)
constexpr int kSendRetries = 3;            // per frame
constexpr uint32_t kSendTimeoutMs = 120;   // wait for the MAC-level ACK callback
constexpr uint32_t kAckWaitMs = 300;       // wait for the application ACK
constexpr int kFailsBeforeRescan = 3;      // consecutive failed reports -> channel scan
constexpr uint32_t kHelloPeriodMs = 3000;  // unpaired: one HELLO sweep every 3 s
constexpr uint32_t kForgetHoldMs = 3000;
constexpr uint8_t kCpuMhz = 80;            // less self-heating, plenty for this job
}  // namespace cfg
