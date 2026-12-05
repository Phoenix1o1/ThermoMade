#include "ota.h"
#include <Arduino.h>
#include "node_config.h"
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef TM_AP_PASS
#define TM_AP_PASS "termomade"   // same default as the base (main.cpp)
#endif

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#include <ESP8266httpUpdate.h>
#else
#include <HTTPUpdate.h>
#include <WiFi.h>
#endif

namespace {
constexpr uint32_t kJoinMs = 20000;

// Strongest network called TM_AP_SSID, or starting with "TermoMade-".
bool findBase(char* ssid, size_t n) {
    const int k = WiFi.scanNetworks();
    int best = -1, best_rssi = -1000;
    for (int i = 0; i < k; ++i) {
        const String s = WiFi.SSID(i);
#ifdef TM_AP_SSID
        const bool match = s == TM_AP_SSID;
#else
        const bool match = s.startsWith("TermoMade-");
#endif
        if (match && WiFi.RSSI(i) > best_rssi) {
            best = i;
            best_rssi = WiFi.RSSI(i);
        }
    }
    if (best >= 0) snprintf(ssid, n, "%s", WiFi.SSID(best).c_str());
    WiFi.scanDelete();
    return best >= 0;
}
}  // namespace

namespace ota {

const char* imageName() {
#if defined(TM_NODE_OLED)
#define TM_IMG_BOARD "heltec8_"
#elif defined(ESP8266)
#define TM_IMG_BOARD "node8266_"
#else
#define TM_IMG_BOARD "node_"
#endif
#if defined(TM_NODE_SENSOR_DHT22)
#define TM_IMG_SENSOR "dht22"
#elif defined(TM_NODE_SENSOR_SHT31)
#define TM_IMG_SENSOR "sht31"
#else
#define TM_IMG_SENSOR "sht4x"
#endif
    return TM_IMG_BOARD TM_IMG_SENSOR;
}

bool run() {
    char ssid[33] = "";
    Serial.printf("[ota] looking for the base's Wi-Fi (image %s.bin)\n", imageName());
#if defined(ESP32)
    disableLoopWDT();   // scanning + download take longer than the loop watchdog allows
#endif
    bool ok = findBase(ssid, sizeof ssid);
    if (!ok) Serial.println("[ota] base Wi-Fi not found");
    if (ok) {
        WiFi.begin(static_cast<const char*>(ssid), static_cast<const char*>(TM_AP_PASS));
        const uint32_t t0 = millis();
        while (WiFi.status() != WL_CONNECTED && millis() - t0 < kJoinMs) delay(100);
        ok = WiFi.status() == WL_CONNECTED;
        Serial.printf("[ota] join %s: %s\n", ssid, ok ? "ok" : "FAILED (password? build the node with the base's secrets.h)");
    }
    if (ok) {
        char url[80];
        snprintf(url, sizeof url, "http://192.168.4.1/fw/%s.bin", imageName());
        Serial.printf("[ota] downloading %s\n", url);
        WiFiClient client;
#if defined(ESP8266)
        ESPhttpUpdate.rebootOnUpdate(true);
        const t_httpUpdate_return r = ESPhttpUpdate.update(client, url);
        if (r != HTTP_UPDATE_OK)
            Serial.printf("[ota] FAILED: %s\n", ESPhttpUpdate.getLastErrorString().c_str());
#else
        httpUpdate.rebootOnUpdate(true);
        const t_httpUpdate_return r = httpUpdate.update(client, url);
        if (r != HTTP_UPDATE_OK) Serial.printf("[ota] FAILED: %s\n", httpUpdate.getLastErrorString().c_str());
#endif
        ok = false;   // still here: no new firmware (a good one restarts the node)
    }
    WiFi.disconnect();
#if defined(ESP32)
    enableLoopWDT();
#endif
    return ok;
}

}  // namespace ota
