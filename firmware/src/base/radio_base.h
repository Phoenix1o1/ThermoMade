// TermoMade base — ESP-NOW server on the soft-AP interface.
//  * node registry (MAC, role) persisted in NVS "tmnodes"
//  * pairing window (60 s): HELLO from an unknown MAC -> HelloAck with net id + role
//  * telemetry -> RoomSample to the control task, node RTC time -> timekeeper
//  * every telemetry is answered at once with an ACK built from the latest Snapshot
//  * protocol v2: frames signed with TM_NET_KEY (tm_netkey.h), telemetry freshness per node
#pragma once
#include <cstdint>

namespace radio_base {
// Health of a node, from its last accepted telemetry.
struct NodeInfo {
    bool valid = false;
    uint8_t node_type = 0;
    uint8_t fw_major = 0, fw_minor = 0;
    uint16_t uptime_min = 0;
    uint32_t boot = 0;            // node boot counter (restarts)
    bool sensor_error = false;    // its climate sensor failed on the last read
    uint16_t err_streak = 0;      // consecutive failed reads (node fw >= 0.4)
    uint16_t err_total = 0;
    bool has_rtc = false;
    bool low_battery = false;
    uint16_t battery_mv = 0;      // 0 = no battery measured (USB / mains)
    int8_t battery_pct = -1;      // -1 = unknown
    int8_t rssi = 0;
};

bool begin(uint8_t net_id, uint8_t channel, const char* ssid, const char* pass);
void startTask();                 // radio task on core 0
void setTxPower(uint8_t quarter_dbm);   // Wi-Fi/ESP-NOW transmit power, 8..78 (2..19.5 dBm)
// The Wi-Fi channel in use. It must be right: a searching node is told this number (HelloAck).
void setChannel(uint8_t ch);
uint8_t channel();
uint32_t anyNodeAgeMs();          // ms since the last frame of any node, UINT32_MAX = never
void openPairing();               // 60 s window
bool pairingOpen();
void forgetAll();                 // done by the radio task within 0.5 s
// Command for the room node (tmp::kCmdIdentify / kCmdReboot / kCmdForget / kCmdOta), sent right
// after the ACK of its next report (<= 30 s). Forget also removes the node here. False if none is paired.
bool sendCommand(uint8_t cmd);
bool commandPending();
// Link info for the UI / snapshot.
bool roomPaired();
int8_t roomRssi();
uint32_t roomAgeS();              // UINT32_MAX if never heard
bool roomInfo(NodeInfo* out);     // false if no room node or nothing heard yet
}  // namespace radio_base
