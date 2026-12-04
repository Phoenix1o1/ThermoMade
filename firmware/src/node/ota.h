// TermoMade room node — firmware update over the air, from the base (no internet needed).
//
// 1. Put the new node image on the base's SD card as /fw/<image name>.bin (web page, Sistema ->
//    "Carica file", or tools/ota/tm_ota.py), name as imageName() below, e.g. heltec8_sht31.bin.
// 2. Ask the node to update: base console `node ota`, or the web page. The base sends kCmdOta
//    after the node's next report (<= 30 s).
// 3. The node joins the base's Wi-Fi (SSID "TermoMade-XXXX" or TM_AP_SSID, password TM_AP_PASS
//    from secrets.h: build the node with the same secrets.h as the base), downloads
//    http://192.168.4.1/fw/<image name>.bin, checks and writes it, and restarts. If anything
//    fails it goes back to ESP-NOW and carries on with the old firmware.
// Node console: `ota` tries the same by hand.
#pragma once

namespace ota {
const char* imageName();   // e.g. "heltec8_sht31" (board family + sensor, = the PlatformIO env)
// Blocking (up to ~60 s), the radio is busy meanwhile. Returns only if the update failed.
bool run();
}  // namespace ota
