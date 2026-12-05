// TermoMade base — firmware update from the SD card, and the rollback guard for every update.
//
// Update from the card: put the new image on the SD card as /fw/base_cyd.bin (web page "Carica
// file", tools/bench/push_sd.py over USB, or take the card out and copy it), then open the update
// window on the device (MANUTENZIONE -> AGGIORNA BASE) and press "Aggiorna termostato dalla scheda
// SD" on the web page, or type `update [/fw/file.bin]` on the console (no window needed there). The image is checked by the Update library and
// only a complete, valid one is activated; the reboot goes through the control task (valve closes,
// settings saved, 5 min boot pause).
//
// Rollback guard: a new image (from the web page or from the card) starts "on trial". It is
// confirmed after kConfirmS of normal running (control task alive, snapshots published); if it
// crashes or hangs before that, the next reset goes back to the previous firmware automatically
// (bootloader rollback, CONFIG_APP_ROLLBACK_ENABLE in the Arduino core).
#pragma once
#include <cstddef>
#include <cstdint>

namespace fw_update {
constexpr uint32_t kConfirmS = 120;
// Start flashing `path` from the SD card in a background task. false + reason in msg if it
// cannot start (no card, no file, not an ESP32 image, already running).
bool startFromSd(const char* path, char* msg, size_t n);
bool busy();
uint8_t progressPct();
// Control task, once per second: confirms the running image after kConfirmS of uptime.
void confirmIfHealthy(uint32_t uptime_s, bool control_ok);
bool pendingVerify();   // running image not confirmed yet (just updated)
}  // namespace fw_update
