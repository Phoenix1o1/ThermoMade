#include "fw_update.h"
#include <Arduino.h>
#include <SD.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <atomic>
#include "logger.h"
#include "shared.h"
#include "timekeeper.h"

// Arduino core hook: returning true leaves a freshly updated image in PENDING_VERIFY, so the
// bootloader rolls back if it never gets confirmed (confirmIfHealthy below).
extern "C" bool verifyRollbackLater() { return true; }

namespace {
std::atomic<bool> g_busy{false};
std::atomic<uint8_t> g_pct{0};
char g_path[48];
bool g_confirmed = false;

void task(void*) {
    bool ok = false;
    size_t size = 0;
    // the logger shares the card: take it for the whole copy (a few seconds), the log queue
    // buffers meanwhile
    if (logger::lockCard(2000)) {
        File f = SD.open(g_path, FILE_READ);
        size = f ? f.size() : 0;
        if (f && size > 0 && f.peek() == 0xE9 && Update.begin(size, U_FLASH)) {
            static uint8_t buf[4096];
            size_t done = 0;
            ok = true;
            while (ok && done < size) {
                const size_t n = f.read(buf, sizeof buf);
                if (n == 0 || Update.write(buf, n) != n) ok = false;
                done += n;
                g_pct = static_cast<uint8_t>(done * 100u / size);
                vTaskDelay(1);
            }
            ok = ok && Update.end(true);
            if (!ok) {
                Serial.printf("[fw] update from %s FAILED: %s\n", g_path, Update.errorString());
                Update.abort();
            }
        } else {
            Serial.printf("[fw] %s: not a valid ESP32 image or Update.begin failed\n", g_path);
        }
        if (f) f.close();
        logger::unlockCard();
    } else {
        Serial.println("[fw] SD card busy or missing");
    }
    char line[128];
    snprintf(line, sizeof line, "firmware update from SD %s: %s (%lu bytes)", g_path, ok ? "ok, restarting" : "FAILED",
             static_cast<unsigned long>(size));
    logger::text(line, timekeeper::now());
    Serial.println(line);
    if (ok) {
        Request r;
        r.type = ReqType::Reboot;
        shared::postRequest(r, 1000);
    }
    g_busy = false;
    vTaskDelete(nullptr);
}
}  // namespace

namespace fw_update {

bool startFromSd(const char* path, char* msg, size_t n) {
    if (g_busy) { snprintf(msg, n, "update already running"); return false; }
    if (!path || path[0] != '/' || strstr(path, "..") || strlen(path) >= sizeof g_path) {
        snprintf(msg, n, "bad path");
        return false;
    }
    if (!logger::sdOk()) { snprintf(msg, n, "no SD card"); return false; }
    if (!SD.exists(path)) { snprintf(msg, n, "%s not on the SD card", path); return false; }
    strncpy(g_path, path, sizeof g_path - 1);
    g_path[sizeof g_path - 1] = 0;
    g_busy = true;
    g_pct = 0;
    if (xTaskCreatePinnedToCore(task, "fwsd", 6144, nullptr, 1, nullptr, 0) != pdPASS) {
        g_busy = false;
        snprintf(msg, n, "no memory for the update task");
        return false;
    }
    snprintf(msg, n, "flashing %s, the thermostat restarts when done", g_path);
    return true;
}

bool busy() { return g_busy; }
uint8_t progressPct() { return g_pct; }

bool pendingVerify() {
    esp_ota_img_states_t st;
    const esp_partition_t* p = esp_ota_get_running_partition();
    return !g_confirmed && p && esp_ota_get_state_partition(p, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
}

void confirmIfHealthy(uint32_t uptime_s, bool control_ok) {
    if (g_confirmed || uptime_s < kConfirmS || !control_ok) return;
    if (!pendingVerify()) {   // flashed over USB, or already confirmed
        g_confirmed = true;
        return;
    }
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        g_confirmed = true;
        Serial.println("[fw] new firmware confirmed (no rollback)");
        logger::text("new firmware confirmed after 2 min of normal running", timekeeper::now());
    }
}

}  // namespace fw_update
